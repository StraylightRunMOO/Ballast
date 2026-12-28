#define BALLAST_IMPLEMENTATION
#include "ballast.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do {if(!(x)){fprintf(stderr,"%d: %s\n",__LINE__,#x);return 1;}}while(0)
typedef struct backing {unsigned char b[32];uint64_t fail;} backing;
static bl_status read_at(void *ctx,uint64_t off,void *out,size_t n)
{
    backing *b=ctx;
    if(off==b->fail) return BL_IO;
    memcpy(out,b->b+(size_t)off,n);return BL_OK;
}
static bl_status write_at(void *ctx,uint64_t off,const void *in,size_t n)
{ backing *b=ctx; memcpy(b->b+(size_t)off,in,n);return BL_OK; }
int main(void)
{
    backing b={{0},UINT64_MAX};
    bl_source src={32,&b,read_at,write_at};
    unsigned char arena[16]; bl_slot slots[2];bl_pool p;
    bl_request r[2]={{&src,16,1,{0,0}},{&src,0,0,{0,0}}};
    bl_lease out[2],tmp[2],l;bl_stats before;
    CHECK(bl_init(&p,arena,sizeof(arena),slots,2,8)==BL_OK);
    CHECK(bl_prefetch(&p,&src,0,(bl_hint){0,0})==BL_OK);
    CHECK(bl_prefetch(&p,&src,8,(bl_hint){1,99})==BL_OK);
    before=p.stats;
    CHECK(bl_admit(&p,r,2)==BL_OK);
    CHECK(p.stats.hits==before.hits && p.stats.misses==before.misses);
    CHECK(bl_acquire_group(&p,r,2,out,tmp)==BL_OK);
    CHECK(p.stats.hits==before.hits+1 && p.stats.misses==before.misses+1);
    CHECK(out[0].writable && !out[1].writable);
    *(unsigned char *)out[0].writable=77;
    CHECK(bl_acquire(&p,&src,8,0,(bl_hint){0,0},&l)==BL_BUSY);
    CHECK(bl_release(&p,&out[0])==BL_OK && bl_release(&p,&out[1])==BL_OK);
    CHECK(bl_detach(&p,NULL)==BL_OK && b.b[16]==77);
    CHECK(bl_prefetch(&p,&src,0,(bl_hint){0,0})==BL_OK);
    b.fail=16; r[1].write=1;
    memset(out,0,sizeof(out));
    CHECK(bl_acquire_group(&p,r,2,out,tmp)==BL_IO);
    CHECK(out[0].pool==NULL && out[1].pool==NULL);
    CHECK(!slots[0].pinned && !slots[1].pinned && !slots[0].dirty && !slots[1].dirty);
    r[0]=r[1];CHECK(bl_admit(&p,r,2)==BL_ARGUMENT);
    puts("ballast grouped admission and failure rollback passed");return 0;
}
