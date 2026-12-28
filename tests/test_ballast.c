#define BALLAST_IMPLEMENTATION
#include "ballast.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"%d: %s\n",__LINE__,#x); return 1; } } while(0)
typedef struct fixture { unsigned char data[33]; int fail_read,fail_write; } fixture;
static bl_status rd(void *ctx,uint64_t off,void *p,size_t n) {
    fixture *f=ctx;
    if(f->fail_read) return BL_IO;
    memcpy(p,f->data+(size_t)off,n); return BL_OK;
}
static bl_status wr(void *ctx,uint64_t off,const void *p,size_t n) {
    fixture *f=ctx;
    if(f->fail_write) return BL_IO;
    memcpy(f->data+(size_t)off,p,n); return BL_OK;
}
int main(void) {
    fixture f={{0},0,0};
    bl_source s={sizeof(f.data),&f,rd,wr}, ro={sizeof(f.data),&f,rd,NULL};
    bl_hint normal={0,0}, soon={1,1}, far={99,1};
    unsigned char arena[16];
    bl_slot slots[2];
    bl_pool p;
    bl_lease a,b,c,stale;
    CHECK(bl_init(&p,arena,sizeof(arena),slots,3,8)==BL_RANGE);
    CHECK(bl_init(&p,arena,sizeof(arena),slots,2,8)==BL_OK);
    CHECK(bl_acquire(&p,&ro,0,1,normal,&a)==BL_READONLY);
    CHECK(bl_acquire(&p,&s,1,0,normal,&a)==BL_RANGE);
    CHECK(bl_acquire(&p,&s,0,1,normal,&a)==BL_OK);
    ((unsigned char *)a.writable)[0]=42;
    CHECK(bl_acquire(&p,&s,8,0,normal,&b)==BL_OK);
    CHECK(bl_acquire(&p,&s,16,0,normal,&c)==BL_BUSY);
    CHECK(bl_detach(&p,NULL)==BL_BUSY);
    CHECK(bl_flush(&p,NULL)==BL_BUSY);
    stale=a;
    CHECK(bl_release(&p,&a)==BL_OK);
    CHECK(bl_release(&p,&stale)==BL_ARGUMENT);
    f.fail_write=1;
    CHECK(bl_acquire(&p,&s,16,0,normal,&c)==BL_IO);
    CHECK(bl_acquire(&p,&s,0,0,normal,&a)==BL_OK);
    CHECK(((const unsigned char *)a.data)[0]==42 && !a.writable);
    CHECK(bl_release(&p,&stale)==BL_ARGUMENT);
    CHECK(bl_release(&p,&a)==BL_OK);
    f.fail_write=0;
    CHECK(bl_acquire(&p,&s,16,0,normal,&c)==BL_OK);
    CHECK(f.data[0]==42);
    CHECK(bl_release(&p,&b)==BL_OK && bl_release(&p,&c)==BL_OK);
    CHECK(bl_detach(&p,NULL)==BL_OK);
    CHECK(p.stats.resident_bytes==0 && p.stats.peak_bytes==16);
    CHECK(bl_prefetch(&p,&s,0,soon)==BL_OK);
    CHECK(bl_prefetch(&p,&s,8,far)==BL_OK);
    CHECK(bl_prefetch(&p,&s,16,normal)==BL_OK);
    CHECK(bl_acquire(&p,&s,0,0,soon,&a)==BL_OK);
    CHECK(bl_release(&p,&a)==BL_OK);
    CHECK(bl_detach(&p,NULL)==BL_OK);
    f.fail_read=1;
    CHECK(bl_prefetch(&p,&s,0,normal)==BL_IO);
    CHECK(p.stats.resident_bytes==0);
    f.fail_read=0;
    CHECK(bl_acquire(&p,&s,32,1,normal,&a)==BL_OK && a.length==1);
    *(unsigned char *)a.writable=73;
    CHECK(bl_release(&p,&a)==BL_OK);
    CHECK(bl_detach(&p,NULL)==BL_OK && f.data[32]==73);
    puts("ballast: pinning, bounds, stale leases, next use, I/O failure and final blocks passed");
    return 0;
}
