/* libSystem v0 host tests: start-up and exit (init.c, exit.c). Our own code. */
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "check.h"
#include "ls.h"

void c2o___ls_host_init(int argc, char **argv, char **envp);
int *c2o__NSGetArgc(void);
char ***c2o__NSGetArgv(void);
char ***c2o__NSGetEnviron(void);
const char *c2o_getprogname(void);
void c2o_setprogname(const char *);

static int out_fd = -1;
static void h1(void) { (void)!write(out_fd, "1", 1); }
static void h2(void) { (void)!write(out_fd, "2", 1); }
static void h3(void) { (void)!write(out_fd, "3", 1); c2o_atexit(h1); }

int main(void) {
    char *argv[] = { "/a/b/prog", "x", 0 }, *envp[] = { "A=1", 0 };
    c2o___ls_host_init(2, argv, envp);
    CHECK(*c2o__NSGetArgc() == 2);
    CHECK(*c2o__NSGetArgv() == argv);
    CHECK(*c2o__NSGetEnviron() == envp && c2o_environ == envp);
    c2o_setprogname("/a/b/prog");
    CHECK_STR(c2o_getprogname(), "prog");
    c2o_setprogname("plain");
    CHECK_STR(c2o_getprogname(), "plain");
    c2o___ls_host_init(0, 0, 0);
    CHECK(c2o_environ && c2o_environ[0] == 0);   /* never a null environ */
    *c2o___error() = 5;
    CHECK(*c2o___error() == 5);

    /* exit runs handlers last-first, including one added while exiting,
     * then ends with the status. */
    int fds[2], st = 0;
    CHECK(pipe(fds) == 0);
    pid_t pid = fork();
    if (pid == 0) {
        close(fds[0]);
        out_fd = fds[1];
        c2o_atexit(h1);
        c2o_atexit(h2);
        c2o_atexit(h3);
        c2o_exit(7);
    }
    close(fds[1]);
    char got[8] = { 0 };
    ssize_t n = 0, k;
    while ((k = read(fds[0], got + n, sizeof got - 1 - (size_t)n)) > 0) n += k;
    waitpid(pid, &st, 0);
    CHECK_STR(got, "3121");
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 7);
    pid = fork();
    if (pid == 0) c2o_abort();
    waitpid(pid, &st, 0);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 134);
    CHECK_DONE("test_ls_init");
}
