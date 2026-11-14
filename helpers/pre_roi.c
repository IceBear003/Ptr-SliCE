/* Add a checkpoint exit immediately before the original workbegin call.
 * Original benchmark and libhooks remain byte-identical. Resolve before ROI.
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <dlfcn.h>
#include <unistd.h>
extern void *dlsym_225(void *, const char *);
__asm__(".symver dlsym_225,dlsym@GLIBC_2.2.5");
extern void m5_exit(uint64_t);
static void (*real_begin)(uint64_t,uint64_t);
__attribute__((constructor)) static void prepare(void) {
    real_begin = (void (*)(uint64_t,uint64_t))dlsym_225(RTLD_NEXT,"m5_work_begin");
    if (!real_begin) _exit(126);
}
void m5_work_begin(uint64_t work, uint64_t thread) {
    m5_exit(0);
    real_begin(work,thread);
}
