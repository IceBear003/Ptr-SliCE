/* Freestanding, project-owned x86 functional workload, not SPEC.
 * No libc, pthread, simulated oracle, or simulator-specific data bypass.
 * The volatile 8 KiB working set exceeds the test cache's 2 KiB payload.
 */
#include <stdint.h>
enum {LINES=128,WORDS=8};
static volatile uint64_t rows[LINES][WORDS] __attribute__((aligned(64)));
static char message[]="PACT_CPU passed digest=0000000000000000\n";
static int output(const char *data,unsigned length){
    long result;
    __asm__ volatile("syscall":"=a"(result):"a"(1L),"D"(1L),"S"(data),"d"((long)length):"rcx","r11","memory");
    return result==(long)length?0:2;
}
static int failed(void){
    static const char error[]="PACT_CPU FAIL\n";
    output(error,sizeof(error)-1);return 1;
}
static uint64_t initial(unsigned line,unsigned word){
    switch(line&3){
      case 0:return 0;
      case 1:return 0xfedcba9876543210ULL^(uint64_t)line;
      case 2:return 0x100000000ULL+16*(uint64_t)line+word;
      default:{
          uint64_t x=0x9e3779b97f4a7c15ULL*(1+8*(uint64_t)line+word);
          x^=x>>30;x*=0xbf58476d1ce4e5b9ULL;x^=x>>27;
          x*=0x94d049bb133111ebULL;return x^(x>>31);
      }
    }
}
static unsigned char update(unsigned line,unsigned offset){return (unsigned char)(17*line+13*offset+9);}
int benchmark_main(void){
    for(unsigned line=0;line<LINES;line++)
        for(unsigned word=0;word<WORDS;word++)rows[line][word]=initial(line,word);
    // Reverse traversal forces dirty eviction / backing refetch, not just hits.
    for(unsigned n=LINES;n;n--)
        for(unsigned word=0;word<WORDS;word++)if(rows[n-1][word]!=initial(n-1,word))return failed();
    for(unsigned line=0;line<LINES;line++){
        volatile unsigned char *bytes=(volatile unsigned char *)rows[line];
        bytes[0]=update(line,0);bytes[31]=update(line,31);bytes[63]=update(line,63);
    }
    // Non-LOCKED inc uses x86 READ_MODIFY_WRITE permission checking. It is
    // deliberately NOT a locked CPU atomic instruction or a SwapReq.
    __asm__ volatile("incq %0":"+m"(rows[0][3])::"memory","cc");
    uint64_t digest=14695981039346656037ULL;
    for(unsigned line=0;line<LINES;line++){
        volatile unsigned char *bytes=(volatile unsigned char *)rows[line];
        for(unsigned offset=0;offset<64;offset++){
            unsigned char want=(unsigned char)(initial(line,offset/8)>>(8*(offset%8)));
            if(offset==0||offset==31||offset==63)want=update(line,offset);
            if(line==0&&offset==24)want=1;
            unsigned char actual=bytes[offset];if(actual!=want)return failed();
            digest=(digest^actual)*1099511628211ULL;
        }
    }
    static const char digits[]="0123456789abcdef";
    unsigned start=sizeof("PACT_CPU passed digest=")-1;
    for(unsigned i=0;i<16;i++)message[start+i]=digits[(digest>>(4*(15-i)))&15];
    // SE write() reads guest bytes through functional memory access. The
    // modified message must come from encoded cache data, not stale backing.
    return output(message,sizeof(message)-1);
}
