#include <gem5/m5ops.h>
#include "m5_mmap.h"

#include <sched.h>
#include <stdio.h>
#include <termios.h>
#include <unistd.h>

int ptrslice_coremark_main(int argc, char **argv);
void __real_start_time(void);
void __real_stop_time(void);

void __wrap_start_time(void)
{
    __real_start_time();
    m5_work_begin(0, 0);
}

void __wrap_stop_time(void)
{
    __real_stop_time();
    m5_work_end(0, 0);
}

int main(int argc, char **argv)
{
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    CPU_SET(0, &cpus);
    if (sched_setaffinity(0, sizeof(cpus), &cpus) != 0) {
        perror("sched_setaffinity");
        return 1;
    }
    m5op_addr = 0xffff0000;
    map_m5_mem();
    m5_exit_addr(0);
    if (ptrslice_coremark_main(argc, argv) != 0) {
        m5_fail(0, 1);
        return 1;
    }
    puts("PTRSLICE_COREMARK_COMPLETE");
    if (fflush(stdout) || tcdrain(STDOUT_FILENO)) {
        m5_fail(0, 1);
        return 1;
    }
    m5_exit(0);
    return 0;
}
