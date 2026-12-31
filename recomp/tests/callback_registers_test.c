/* A call into the game from the runtime (w32_callback) gives every register the caller may still need back, ecx (the
 * object pointer of a C++ method) included, and passes the arguments and the result. */
#include "w32.h"
#include <assert.h>
#include <pthread.h>
#include <sys/mman.h>
#include <setjmp.h>
uint8_t *G_MEM; int w32_protect_memory;
__thread jmp_buf *fault_jmp; __thread uint32_t fault_pc; __thread const char *fault_what; __thread Ctx *w32_cur_ctx;
void w32_crash_thread_at(uint32_t x){(void)x;} void w32_crash_thread(const char *x){(void)x;}
void w32_crash_wait_begin(int a,uint32_t b,uint32_t c){(void)a;(void)b;(void)c;} void w32_crash_wait_end(void){}
void rt_unhandled(Ctx *c,uint32_t pc,const char *s){(void)c;(void)pc;fprintf(stderr,"%s\n",s);abort();}
__thread uint32_t rt_host_rc;
static int calls;
void rt_call(Ctx *c,uint32_t fn){
 assert(fn==0x401000);calls++;
 assert(rt_r32(G_MEM,c->esp+4)==11&&rt_r32(G_MEM,c->esp+8)==22);
 c->eax=33;c->ebx=c->ecx=c->edx=c->esi=c->edi=c->ebp=0x310000;c->esp+=12;
}
int main(void){
 G_MEM=mmap(0,1ull<<32,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON|MAP_NORESERVE,-1,0);assert(G_MEM!=MAP_FAILED);
 w32_process_heap=heap_create(0,0);uint32_t sp=vm_alloc(0,1<<20,0x3000,4)+(1<<20)-64,a[2]={11,22};
 Ctx c={.esp=sp,.ebx=1,.ecx=2,.esi=3,.edi=4,.ebp=5};
 assert(w32_callback(&c,0x401000,2,a)==33&&calls==1);
 assert(c.esp==sp&&c.ebx==1&&c.esi==3&&c.edi==4&&c.ebp==5);
 assert(c.ecx==2);
 return 0;
}
