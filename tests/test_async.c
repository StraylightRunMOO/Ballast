#define BALLAST_IMPLEMENTATION
#include "ballast_async.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do {if(!(x)){fprintf(stderr,"%d: %s\n",__LINE__,#x);return 1;}}while(0)
static bl_status rd(void *ctx,uint64_t off,void *out,size_t n)
{(void)ctx;memset(out,(int)off,n);return BL_OK;}
int main(void)
{
    unsigned char arena[16]; bl_slot slots[2];bl_pool p;bl_async a;
    bl_source s={32,NULL,rd,NULL};bl_async_task queue[2];
    pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;bl_lease l;
    CHECK(bl_init(&p,arena,sizeof(arena),slots,2,8)==BL_OK);
    CHECK(bl_acquire(&p,&s,0,0,(bl_hint){0,0},&l)==BL_OK);
    CHECK(bl_async_start(&a,&p,&lock,queue,2)==BL_OK);
    CHECK(bl_async_submit(&a,(bl_async_task){&s,8,{0,0}})==BL_OK);
    CHECK(bl_async_submit(&a,(bl_async_task){&s,16,{0,0}})==BL_OK);
    CHECK(bl_async_stop(&a)==BL_OK && a.completed==2 && a.failed==0);
    CHECK(bl_async_start(&a,&p,&lock,queue,2)==BL_OK);
    CHECK(pthread_mutex_lock(&lock)==0);
    CHECK(bl_async_submit(&a,(bl_async_task){&s,8,{0,0}})==BL_OK);
    CHECK(bl_async_submit(&a,(bl_async_task){&s,16,{0,0}})==BL_OK);
    {
        bl_status third=bl_async_submit(&a,(bl_async_task){&s,16,{0,0}});
        CHECK(third==BL_OK||third==BL_BUSY);
        CHECK(bl_async_submit(&a,(bl_async_task){&s,16,{0,0}})==BL_BUSY);
        CHECK(pthread_mutex_unlock(&lock)==0);
        CHECK(bl_async_stop(&a)==BL_OK && a.completed==(third==BL_OK?3u:2u) && a.failed==0);
    }
    CHECK(*(const unsigned char *)l.data==0);
    CHECK(bl_release(&p,&l)==BL_OK);
    CHECK(bl_acquire(&p,&s,16,0,(bl_hint){0,0},&l)==BL_OK);
    CHECK(*(const unsigned char *)l.data==16);
    CHECK(bl_release(&p,&l)==BL_OK && bl_detach(&p,NULL)==BL_OK);
    CHECK(pthread_mutex_destroy(&lock)==0);
    puts("ballast asynchronous bounded queue passed");return 0;
}
