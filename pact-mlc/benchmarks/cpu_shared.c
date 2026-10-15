/* Project-owned two-thread correctness stress, no simulator diagnostics or
 * forced predictions. Linux clone shares VM; each actual CPU has its own L1.
 * Parent writes a full row; child checks it and performs three byte writes;
 * parent checks the newest bytes. Independent read-only pressure evicts dirty
 * data and creates genuine forwarding / recalls. Not SPEC or a performance ROI.
 */
#include <stdint.h>
#include <stdatomic.h>
enum {ROUNDS=128,WORDS=8,PRESSURE_LINES=32};
static volatile uint64_t rows[ROUNDS][WORDS] __attribute__((aligned(4096)));
static volatile uint64_t hot[WORDS] __attribute__((aligned(4096)));
#define PV(c,l) (0x456789ab00000000ULL+256*(c)+(l))
#define PR(c,l) {PV(c,l),PV(c,l),PV(c,l),PV(c,l),PV(c,l),PV(c,l),PV(c,l),PV(c,l)}
#define PS(c) {PR(c,0),PR(c,1),PR(c,2),PR(c,3),PR(c,4),PR(c,5),PR(c,6),PR(c,7), \
    PR(c,8),PR(c,9),PR(c,10),PR(c,11),PR(c,12),PR(c,13),PR(c,14),PR(c,15), \
    PR(c,16),PR(c,17),PR(c,18),PR(c,19),PR(c,20),PR(c,21),PR(c,22),PR(c,23), \
    PR(c,24),PR(c,25),PR(c,26),PR(c,27),PR(c,28),PR(c,29),PR(c,30),PR(c,31)}
static volatile uint64_t pressure[2][PRESSURE_LINES][WORDS] __attribute__((aligned(4096)))={PS(0),PS(1)};
static _Atomic uint64_t phase __attribute__((aligned(64)));
static _Atomic uint64_t atomic_count __attribute__((aligned(64)));
static _Atomic uint64_t child_status __attribute__((aligned(64)));
static unsigned char child_stack[8192] __attribute__((aligned(4096)));
static char message[]="PACT_SHARED passed rounds=128 atomic=256 digest=0000000000000000\n";
extern long start_worker(void *stack_top);
static uint64_t value(unsigned round,unsigned word){
    switch(round&3){
        case 0:return 0;
        case 1:return 0x1234567800000000ULL+round;
        case 2:return 0x200000000ULL+64*(uint64_t)round+word;
        default:{uint64_t x=0x9e3779b97f4a7c15ULL*(1+8*(uint64_t)round+word);
            x^=x>>30;x*=0xbf58476d1ce4e5b9ULL;x^=x>>27;x*=0x94d049bb133111ebULL;return x^(x>>31);}
    }
}
static unsigned char changed(unsigned round,unsigned offset){return (unsigned char)(11*round+7*offset+3);}
static uint64_t pressure_value(unsigned cpu,unsigned line){return 0x456789ab00000000ULL+256*cpu+line;}
static int disturb(unsigned cpu){
    for(unsigned i=0;i<PRESSURE_LINES;i++){
        uint64_t data=pressure[cpu][i][0];
        if(data!=pressure_value(cpu,i))return 1;
    }
    return 0;
}
static int wait_for(uint64_t wanted){
    for(unsigned spins=0;spins<1000000;spins++){
        if(atomic_load_explicit(&phase,memory_order_acquire)==wanted)return 0;
        if(atomic_load_explicit(&child_status,memory_order_relaxed))return 1;
        __asm__ volatile("pause":::"memory");
    }
    return 1;
}
int worker_main(void){
    for(unsigned r=0;r<ROUNDS;r++){
        if(wait_for(2*r+1)){atomic_store(&child_status,1);return 1;}
        if(disturb(1)){atomic_store(&child_status,3);return 3;}
        for(unsigned w=0;w<WORDS;w++)if(rows[r][w]!=value(r,w)){
            atomic_store(&child_status,2);return 2;
        }
        volatile unsigned char *bytes=(volatile unsigned char *)rows[r];
        bytes[0]=changed(r,0);bytes[31]=changed(r,31);bytes[63]=changed(r,63);
        // A repeatedly updated, still compact line is the intended S-domain
        // opportunity; keep every word equal without any predictor override.
        for(unsigned w=0;w<WORDS;w++)hot[w]=0x789abc0000000000ULL+r+1;
        atomic_fetch_add_explicit(&atomic_count,1,memory_order_seq_cst);
        atomic_store_explicit(&phase,2*r+2,memory_order_release);
    }
    return 0;
}
static int output(const char *data,unsigned length){
    long result;
    __asm__ volatile("syscall":"=a"(result):"a"(1L),"D"(1L),"S"(data),"d"((long)length):"rcx","r11","memory");
    return result==(long)length?0:3;
}
static int fail(void){static const char text[]="PACT_SHARED FAIL\n";output(text,sizeof(text)-1);return 1;}
int benchmark_main(void){
    // Normal read-only reuse trains the predictor; these are real CPU loads,
    // not injected labels. Pressure exceeds L1, so reuse also reaches LLC.
    for(unsigned warm=0;warm<8;warm++)if(disturb(0)||disturb(1))return fail();
#ifdef PACT_REVOKE_CLONE
    // Diagnostic: an unknown syscall revokes the proof that the pool has no
    // freed/reused holes. getpid itself is harmless; authorization must still
    // remain revoked rather than silently reverting to a high-water guess.
    long ignored;
    __asm__ volatile("syscall":"=a"(ignored):"a"(39L):"rcx","r11","memory");
    (void)ignored;
#endif
    long tid=start_worker(child_stack+sizeof(child_stack));
    if(tid<=0)return fail();
    uint64_t digest=14695981039346656037ULL;
    for(unsigned r=0;r<ROUNDS;r++){
        for(unsigned w=0;w<WORDS;w++)rows[r][w]=value(r,w);
        atomic_fetch_add_explicit(&atomic_count,1,memory_order_seq_cst);
        atomic_store_explicit(&phase,2*r+1,memory_order_release);
        if(wait_for(2*r+2))return fail();
        if(disturb(0))return fail();
        for(unsigned w=0;w<WORDS;w++)if(hot[w]!=0x789abc0000000000ULL+r+1)return fail();
        volatile unsigned char *bytes=(volatile unsigned char *)rows[r];
        for(unsigned b=0;b<64;b++){
            unsigned char want=(unsigned char)(value(r,b/8)>>(8*(b%8)));
            if(b==0||b==31||b==63)want=changed(r,b);
            unsigned char actual=bytes[b];if(actual!=want)return fail();
            digest=(digest^actual)*1099511628211ULL;
        }
    }
    // Read every prior row AFTER all rounds, not just immediately after the
    // private handoff. This catches stale backing refetch and lost dirty data.
    for(unsigned r=0;r<ROUNDS;r++)for(unsigned b=0;b<64;b++){
        unsigned char want=(unsigned char)(value(r,b/8)>>(8*(b%8)));
        if(b==0||b==31||b==63)want=changed(r,b);
        if(((volatile unsigned char *)rows[r])[b]!=want)return fail();
    }
    if(atomic_load(&atomic_count)!=2*ROUNDS||atomic_load(&child_status))return fail();
    static const char digits[]="0123456789abcdef";
    unsigned start=sizeof("PACT_SHARED passed rounds=128 atomic=256 digest=")-1;
    for(unsigned i=0;i<16;i++)message[start+i]=digits[(digest>>(4*(15-i)))&15];
    return output(message,sizeof(message)-1);
}
