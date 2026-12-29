#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#define BALLAST_IMPLEMENTATION
#include "ballast_posix.h"
#include "ballast_numberwang.h"
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do {if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);goto done;}}while(0)
#define OK(r,m) ((r).storage==BL_OK&&(r).math==NW_OK&&(r).rows_done==(m))

enum { K=129, M=257, TILE=4, BLOCK=K*TILE, SLOTS=2 };
typedef struct fixture {
    bl_posix_file file;
    uint64_t fail_at;
    size_t reads;
} fixture;
static bl_status read_at(void *ctx,uint64_t off,void *out,size_t n)
{
    fixture *f=ctx;
    ++f->reads;
    if(off==f->fail_at)return BL_IO;
    return bl_posix_read(&f->file,off,out,n);
}
static nw_i8 weight(size_t r,size_t k)
{
    return (nw_i8)((int)((r*113u+k*173u+(r*k)%17u)%256u)-128);
}
int main(void)
{
    char path[]="/tmp/ballast-wang-XXXXXX";
    fixture f={{-1,0},UINT64_MAX,0};
    bl_source src={(uint64_t)M*K,&f,read_at,NULL};
    bl_pool p;
    bl_slot slots[SLOTS];
    _Alignas(64) unsigned char arena[SLOTS*BLOCK];
    nw_i8 row[K],xi[K];
    float x[K],y[M],yi[M],ref[M];
    nw_cvec_f32 xv={x,K,1};
    nw_cvec_i8 xiv={xi,K,1};
    nw_vec_f32 yv={y,M,1},yiv={yi,M,1};
    bl_nw_result r;
    int rc=1;
    f.file.fd=mkstemp(path);
    if(f.file.fd<0)return 1;
    CHECK(unlink(path)==0);
    for(size_t k=0;k<K;++k) {
        xi[k]=(nw_i8)((int)(k*107u%256u)-128);
        x[k]=(float)xi[k]/128.0f;
    }
    for(size_t i=0;i<M;++i) {
        int64_t sum=0;
        for(size_t k=0;k<K;++k) {
            row[k]=weight(i,k);sum+=(int64_t)row[k]*(int64_t)xi[k];
        }
        ref[i]=(float)((double)sum*0.125/128.0);
        CHECK(bl_posix_write(&f.file,(uint64_t)i*K,row,K)==BL_OK);
        y[i]=NAN;yi[i]=NAN;
    }
    CHECK(bl_init(&p,arena,sizeof(arena),slots,SLOTS,BLOCK)==BL_OK);
    r=bl_nw_gemv_i8_f32(&p,&src,1.0f,0.125f,xv,0.0f,yv);
    CHECK(OK(r,M));
    CHECK(f.reads==(M+TILE-1u)/TILE);CHECK(p.stats.read_bytes==(uint64_t)M*K);
    CHECK(p.stats.peak_bytes==sizeof(arena));
    r=bl_nw_gemv_i8_i8_f32(&p,&src,1.0f,0.125f,xiv,1.0f/128.0f,0.0f,yiv);
    CHECK(OK(r,M));
    for(size_t i=0;i<M;++i) {
        CHECK(yi[i]==ref[i]);CHECK(fabsf(y[i]-ref[i])<1e-3f);
    }
    CHECK(bl_detach(&p,&src)==BL_OK);
    /* Failed I/O after a successful tile: preserve suffix and release all
       leases. Replay uses separate output to avoid applying beta twice. */
    f.fail_at=2u*BLOCK;
    for(size_t i=0;i<M;++i)y[i]=4.0f;
    r=bl_nw_gemv_i8_f32(&p,&src,0.5f,0.125f,xv,0.5f,yv);
    CHECK(r.storage==BL_IO&&r.math==NW_OK&&r.rows_done==2u*TILE);
    for(size_t i=0;i<M;++i)
        CHECK(i<r.rows_done?fabsf(y[i]-(0.5f*ref[i]+2.0f))<1e-3f:y[i]==4.0f);
    CHECK(bl_detach(&p,&src)==BL_OK);
    f.fail_at=0;
    {
        size_t reads=f.reads;
        r=bl_nw_gemv_i8_f32(&p,&src,0.0f,NAN,xv,0.0f,yv);
        CHECK(OK(r,M)&&f.reads==reads);
        for(size_t i=0;i<M;++i)CHECK(y[i]==0.0f);
        r=bl_nw_gemv_i8_i8_f32(&p,&src,1.0f,0.125f,xiv,0.0f,0.0f,yiv);
        CHECK(OK(r,M)&&f.reads==reads);
        for(size_t i=0;i<M;++i)CHECK(yi[i]==0.0f);
        r=bl_nw_gemv_i8_f32(&p,&src,1.0f,NAN,xv,0.0f,yv);
        CHECK(r.math==NW_INVALID_ARGUMENT&&r.rows_done==0&&f.reads==reads);
        --src.size;
        r=bl_nw_gemv_i8_f32(&p,&src,1.0f,1.0f,xv,0.0f,yv);
        CHECK(r.math==NW_INVALID_SHAPE&&r.rows_done==0&&f.reads==reads);
        ++src.size;
        CHECK(bl_init(&p,arena,sizeof(arena),slots,SLOTS,BLOCK-1u)==BL_OK);
        r=bl_nw_gemv_i8_f32(&p,&src,1.0f,1.0f,xv,0.0f,yv);
        CHECK(r.storage==BL_RANGE&&r.rows_done==0&&f.reads==reads);
        CHECK(bl_init(&p,arena,sizeof(arena),slots,SLOTS,BLOCK)==BL_OK);
        xv.data=y;
        r=bl_nw_gemv_i8_f32(&p,&src,1.0f,1.0f,xv,0.0f,yv);
        CHECK(r.math==NW_INVALID_ARGUMENT&&r.rows_done==0&&f.reads==reads);
        xv.data=x;
        for(size_t i=0;i<M;++i)CHECK(y[i]==0.0f);
    }
    f.fail_at=UINT64_MAX;
    {
        size_t reads=f.reads;
        bl_lease l;
        CHECK(bl_acquire(&p,&src,0,0,(bl_hint){0,0},&l)==BL_OK);
        reads=f.reads;
        r=bl_nw_gemv_i8_f32(&p,&src,1.0f,0.125f,xv,0.0f,yv);
        CHECK(r.storage==BL_BUSY&&r.rows_done==0&&f.reads==reads);
        CHECK(bl_release(&p,&l)==BL_OK);
        CHECK(bl_detach(&p,&src)==BL_OK);
        {
            const bl_source empty={0,&f,read_at,NULL};
            const nw_cvec_f32 z={NULL,0,0};
            for(size_t i=0;i<M;++i)y[i]=3.0f;
            r=bl_nw_gemv_i8_f32(&p,&empty,1.0f,NAN,z,2.0f,yv);
            CHECK(OK(r,M)&&f.reads==reads);
            for(size_t i=0;i<M;++i)CHECK(y[i]==6.0f);
        }
    }
    /* Single-block budget and short last row: no assumption of two slots. */
    CHECK(bl_init(&p,arena,BLOCK,slots,1,BLOCK)==BL_OK);
    r=bl_nw_gemv_i8_i8_f32(&p,&src,1.0f,0.125f,xiv,1.0f/128.0f,0.0f,yiv);
    CHECK(OK(r,M)&&p.stats.peak_bytes==BLOCK);
    for(size_t i=0;i<M;++i)CHECK(yi[i]==ref[i]);
    CHECK(bl_detach(&p,&src)==BL_OK);
    printf("Ballast + Numberwang: %d x %d, %d-byte one-block cache; "
           "two activation types, short tail, beta, I/O failure and validation passed\n",M,K,BLOCK);
    rc=0;
done:
    close(f.file.fd);return rc;
}
