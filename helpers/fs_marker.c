#include <gem5/m5ops.h>
#include "m5_mmap.h"

#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    if (strcmp(argv[1], "checkpoint") == 0) {
        m5op_addr = 0xffff0000;
        map_m5_mem();
        m5_exit_addr(0);
        unmap_m5_mem();
    } else if (strcmp(argv[1], "begin") == 0) {
        m5_work_begin(0, 0);
    } else if (strcmp(argv[1], "end") == 0) {
        m5_work_end(0, 0);
    } else if (strcmp(argv[1], "complete") == 0) {
        if (tcdrain(STDOUT_FILENO)) {
            perror("ptrslice console drain");
            m5_fail(0, 1);
            return 1;
        }
        m5_exit(0);
    } else if (strcmp(argv[1], "fail") == 0) {
        m5_fail(0, 1);
        return 1;
    } else {
        fprintf(stderr, "unknown Ptr-SliCE marker: %s\n", argv[1]);
        return 2;
    }
    return 0;
}
