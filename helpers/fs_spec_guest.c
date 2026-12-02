#include <gem5/m5ops.h>
#include "m5_mmap.h"

#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

static int wait_success(pid_t child)
{
    int status;
    pid_t result;
    if (child < 0)
        return 0;
    do {
        result = waitpid(child, &status, 0);
    } while (result < 0 && errno == EINTR);
    return result == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static int run(const char *program, const char *arg)
{
    pid_t child = fork();
    if (child == 0) {
        execl(program, program, arg, (char *)NULL);
        perror(program);
        _exit(127);
    }
    return wait_success(child);
}

static int hash_file(const char *file, char digest[65])
{
    int output[2];
    if (pipe(output) != 0)
        return 0;
    pid_t child = fork();
    if (child == 0) {
        close(output[0]);
        if (dup2(output[1], STDOUT_FILENO) < 0)
            _exit(127);
        close(output[1]);
        execlp("sha256sum", "sha256sum", "--", file, (char *)NULL);
        perror("sha256sum");
        _exit(127);
    }
    close(output[1]);
    char buffer[256];
    size_t prefix = 0;
    ssize_t count;
    do {
        count = read(output[0], buffer, sizeof(buffer));
        if (count > 0 && prefix < 64) {
            size_t copy = (size_t)count < 64 - prefix ? (size_t)count : 64 - prefix;
            memcpy(digest + prefix, buffer, copy);
            prefix += copy;
        }
    } while (count > 0 || (count < 0 && errno == EINTR));
    close(output[0]);
    digest[64] = '\0';
    return wait_success(child) && count == 0 && prefix == 64 &&
           strspn(digest, "0123456789abcdef") == 64;
}

static int fail(const char *stage)
{
    fprintf(stderr, "PTRSLICE_GUEST_FAIL %s\n", stage);
    fflush(stderr);
    tcdrain(STDERR_FILENO);
    m5_fail(0, 1);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s specinvoke validator result-file [...]\n", argv[0]);
        return 2;
    }
    cpu_set_t cores;
    CPU_ZERO(&cores);
    CPU_SET(0, &cores);
    if (sched_setaffinity(0, sizeof(cores), &cores) != 0) {
        perror("sched_setaffinity");
        return 1;
    }
    for (int i = 3; i < argc; ++i) {
        if (unlink(argv[i]) != 0 && errno != ENOENT) {
            perror(argv[i]);
            return 1;
        }
    }

    m5op_addr = 0xffff0000;
    map_m5_mem();
    m5_exit_addr(0);
    m5_work_begin(0, 0);
    if (!run(argv[1], "speccmds.cmd"))
        return fail("workload");
    m5_work_end(0, 0);

    if (!run(argv[2], NULL))
        return fail("validator");
    for (int i = 3; i < argc; ++i) {
        struct stat result;
        char digest[65];
        if (stat(argv[i], &result) != 0 || !S_ISREG(result.st_mode) ||
            result.st_size <= 0 || !hash_file(argv[i], digest)) {
            fprintf(stderr, "Missing or unreadable result %s\n", argv[i]);
            return fail("output");
        }
        printf("PTRSLICE_GUEST_PASS %s\n", digest);
    }
    if (fflush(stdout) != 0 || tcdrain(STDOUT_FILENO) != 0)
        return fail("console-drain");
    m5_exit(0);
    return 0;
}
