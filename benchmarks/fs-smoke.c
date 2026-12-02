#include <gem5/m5ops.h>
#include "m5_mmap.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <termios.h>
#include <unistd.h>

#define WORKERS 4
#define WORDS 32768

static volatile uint64_t data[WORKERS][WORDS];
static uint64_t checksums[WORKERS];

static void *worker(void *arg)
{
    unsigned id = *(unsigned *)arg;
    for (unsigned i = 0; i < WORDS; ++i)
        data[id][i] = i + id;
    for (unsigned i = 0; i < WORDS; ++i)
        checksums[id] += data[id][i];
    return NULL;
}

int main(void)
{
    pthread_t threads[WORKERS];
    unsigned ids[WORKERS];
    m5op_addr = 0xffff0000;
    map_m5_mem();
    m5_exit_addr(0);
    m5_work_begin(0, 0);
    for (unsigned i = 0; i < WORKERS; ++i) {
        ids[i] = i;
        if (pthread_create(&threads[i], NULL, worker, &ids[i]))
            return 1;
    }
    for (unsigned i = 0; i < WORKERS; ++i) {
        if (pthread_join(threads[i], NULL))
            return 1;
    }
    m5_work_end(0, 0);
    puts("PTRSLICE_GUEST_VALUES_BEGIN");
    for (unsigned i = 0; i < WORKERS; ++i) {
        uint64_t reread = 0;
        for (unsigned j = 0; j < WORDS; ++j)
            reread += data[i][j];
        if (reread != checksums[i])
            return 1;
        printf("%llu\n", (unsigned long long)checksums[i]);
    }
    puts("PTRSLICE_GUEST_VALUES_END");
    if (fflush(stdout) || ferror(stdout) || tcdrain(STDOUT_FILENO))
        return 1;
    m5_exit(0);
    return 0;
}
