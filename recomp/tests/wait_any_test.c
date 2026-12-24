/* WaitForMultipleObjects wakes when an object is signalled, not at the next look a millisecond later: two threads pass a
 * turn back and forth 1000 times through waits on two objects each. The link fixture is the thread lifecycle test's. */
#define main thread_lifecycle_main
#include "thread_lifecycle_test.c"
#undef main
#include <pthread.h>
#include <time.h>
void imp_kernel32_WaitForMultipleObjects(Ctx *),imp_kernel32_CreateEventA(Ctx *),imp_kernel32_SetEvent(Ctx *);
static uint32_t list;
static uint32_t call(Ctx *c,uint32_t s,void (*f)(Ctx *),uint32_t a,uint32_t b,uint32_t d,uint32_t e){
 c->esp=s;memset(G_MEM+s,0,32);rt_w32(G_MEM,s+4,a);rt_w32(G_MEM,s+8,b);rt_w32(G_MEM,s+12,d);rt_w32(G_MEM,s+16,e);f(c);return c->eax;
}
static uint32_t wmo(Ctx *c,const uint32_t *h,uint32_t n,uint32_t all,uint32_t ms){
 for(uint32_t i=0;i<n;i++)rt_w32(G_MEM,list+4*i,h[i]);
 return call(c,sp,imp_kernel32_WaitForMultipleObjects,n,list,all,ms);
}
static uint32_t ev(Ctx *c,int manual,int on){uint32_t h=call(c,sp,imp_kernel32_CreateEventA,0,manual,on,0);assert(h);return h;}
static long now_ms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1000+t.tv_nsec/1000000;}
static uint32_t ping,pong,never,teb2,sp3,list3;
static void *other(void *u){
 (void)u;Ctx t={.fs_base=teb2};uint32_t h[2]={never,ping};
 for(int k=0;k<1000;k++){
  for(int i=0;i<2;i++)rt_w32(G_MEM,list3+4*i,h[i]);
  assert(call(&t,sp3,imp_kernel32_WaitForMultipleObjects,2,list3,0,5000)==1);
  call(&t,sp3,imp_kernel32_SetEvent,pong,0,0,0);
 }
 return 0;
}
int main(void){
 G_MEM=mmap(0,1ull<<32,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON|MAP_NORESERVE,-1,0);assert(G_MEM!=MAP_FAILED);
 w32_process_heap=heap_create(0,0);sp=vm_alloc(0,1<<20,0x3000,4);sp3=vm_alloc(0,1<<20,0x3000,4);list=vm_alloc(0,4096,0x3000,4);list3=vm_alloc(0,4096,0x3000,4);
 Ctx c={.fs_base=w32_new_thread_teb(sp,sp+(1<<20))};teb2=w32_new_thread_teb(sp3,sp3+(1<<20));
 ping=ev(&c,0,0);pong=ev(&c,0,0);never=ev(&c,1,0);uint32_t h[2]={never,pong};
 pthread_t t;assert(!pthread_create(&t,0,other,0));long t0=now_ms();
 for(int k=0;k<1000;k++){call(&c,sp,imp_kernel32_SetEvent,ping,0,0,0);assert(wmo(&c,h,2,0,5000)==1);}
 long took=now_ms()-t0;pthread_join(t,0);
 if(took>=1000){fprintf(stderr,"1000 turns took %ld ms\n",took);return 1;}
 /* a signal between two waits isn't lost, and a timeout still ends the wait on time */
 call(&c,sp,imp_kernel32_SetEvent,pong,0,0,0);assert(wmo(&c,h,2,0,0)==1);
 t0=now_ms();assert(wmo(&c,h,2,0,50)==0x102);took=now_ms()-t0;assert(took>=49&&took<200);
 puts("wait_any: 1000 turns between two threads, pending signal and timeout passed");
}
