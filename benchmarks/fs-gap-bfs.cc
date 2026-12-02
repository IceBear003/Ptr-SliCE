#include <gem5/m5ops.h>
extern "C" {
#include "m5_mmap.h"
}

#include <cstdio>
#include <sched.h>
#include <termios.h>
#include <unistd.h>

int ptrslice_gap_main(int argc, char **argv);

int main()
{
    char name[] = "bfs";
    char graph[] = "-f";
    char input[] = "/opt/ptrslice/graph.sg";
    char count[] = "-n";
    char trials[] = "1";
    char verify[] = "-v";
    char root[] = "-r";
    char vertex[] = "0";
    char *args[] = {name, graph, input, count, trials, verify, root, vertex, nullptr};

    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    CPU_SET(0, &cpus);
    if (sched_setaffinity(0, sizeof(cpus), &cpus) != 0) {
        std::perror("sched_setaffinity");
        return 1;
    }

    m5op_addr = 0xffff0000;
    map_m5_mem();
    m5_exit_addr(0);
    m5_work_begin(0, 0);
    if (ptrslice_gap_main(8, args) != 0) {
        m5_fail(0, 1);
        return 1;
    }
    m5_work_end(0, 0);
    std::puts("PTRSLICE_GAP_COMPLETE");
    if (std::fflush(stdout) || tcdrain(STDOUT_FILENO)) {
        m5_fail(0, 1);
        return 1;
    }
    m5_exit(0);
}
