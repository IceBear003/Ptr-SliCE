#include <gem5/m5ops.h>
#include "m5_mmap.h"

#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <termios.h>
#include <unistd.h>

static _Alignas(4096) unsigned char data[64 * 1024];

int main(void)
{
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    CPU_SET(0, &cpus);
    if (sched_setaffinity(0, sizeof(cpus), &cpus) != 0) {
        perror("sched_setaffinity");
        return 1;
    }
    int input = open("/opt/ptrslice/dma-input.bin", O_RDONLY | O_DIRECT);
    if (input < 0) {
        perror("open");
        return 1;
    }

    m5op_addr = 0xffff0000;
    map_m5_mem();
    m5_exit_addr(0);
    m5_work_begin(0, 0);
    ssize_t read_bytes;
    do {
        read_bytes = pread(input, data, sizeof(data), 0);
    } while (read_bytes < 0 && errno == EINTR);
    if (read_bytes != sizeof(data)) {
        m5_fail(0, 1);
        return 1;
    }
    m5_work_end(0, 0);

    close(input);
    for (size_t i = 0; i < sizeof(data); ++i) {
        if (data[i] != (unsigned char)(i ^ (i >> 8))) {
            m5_fail(0, 1);
            return 1;
        }
    }
    puts("PTRSLICE_GUEST_PASS " EXPECTED_SHA256);
    if (fflush(stdout) || tcdrain(STDOUT_FILENO)) {
        m5_fail(0, 1);
        return 1;
    }
    m5_exit(0);
    return 0;
}
