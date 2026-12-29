/*
 * Optional raw INT8 row-streaming adapter for Numberwang (C11).
 * SPDX-License-Identifier: MIT
 */
#ifndef BALLAST_NUMBERWANG_H_INCLUDED
#define BALLAST_NUMBERWANG_H_INCLUDED

#include "ballast.h"
#include "numberwang/quant.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Both statuses must be OK for success. On failure, rows_done identifies
 * the committed output prefix (and can be used to report partial progress).
 * The rest of the output is untouched. Never retry the whole GEMV with a
 * nonzero beta without restoring its original output.
 */
typedef struct bl_nw_result {
    bl_status storage;
    nw_status math;
    size_t rows_done;
} bl_nw_result;

static inline int bl_nw_overlaps_(const void *a, size_t count, size_t elem,
                                 const void *b, size_t bytes)
{
    return nw_strided_byte_span_overlap(a,count,1,elem,b,bytes,1,1);
}

/* Common implementation for the two explicitly distinct activation paths.
 * The source is exactly a whole row-major signed INT8 matrix (no padding,
 * no header, one symmetric scale), with rows=y.n and columns=x.n.
 */
static inline bl_nw_result bl_nw_gemv_i8_(bl_pool *pool,const bl_source *source,
                                         float alpha,float weight_scale,
                                         const void *x,size_t k,size_t elem,
                                         ptrdiff_t stride,float x_scale,
                                         int integer_x,float beta,nw_vec_f32 y)
{
    bl_nw_result r={BL_OK,NW_OK,0};
    size_t arena_bytes,slot_bytes,matrix_bytes,xbytes,ybytes;
    int zero;
    if(!pool||!pool->arena||!pool->slots||!pool->count||!pool->block_size||
       !source||!source->read) {
        r.storage=BL_ARGUMENT;return r;
    }
    if((k&&(!x||stride!=1))||(y.n&&(!y.data||y.stride!=1))) {
        r.math=NW_INVALID_ARGUMENT;return r;
    }
    if(nw_mul_size(pool->count,pool->block_size,&arena_bytes)!=NW_OK||
       nw_mul_size(pool->count,sizeof(bl_slot),&slot_bytes)!=NW_OK||
       nw_mul_size(k,y.n,&matrix_bytes)!=NW_OK||
       nw_mul_size(k,elem,&xbytes)!=NW_OK||
       nw_mul_size(y.n,sizeof(float),&ybytes)!=NW_OK||
       k>(size_t)PTRDIFF_MAX) {
        r.math=NW_OVERFLOW;return r;
    }
    if(source->size!=(uint64_t)matrix_bytes) {
        r.math=NW_INVALID_SHAPE;return r;
    }
    /* Invalid spans and aliases are rejected before any input/output access.
     * Callers still must supply genuinely backed, normally aligned views. */
    if(bl_nw_overlaps_(x,xbytes,1,y.data,ybytes)||
       bl_nw_overlaps_(x,k,elem,pool->arena,arena_bytes)||
       bl_nw_overlaps_(y.data,y.n,sizeof(float),pool->arena,arena_bytes)||
       bl_nw_overlaps_(x,k,elem,pool->slots,slot_bytes)||
       bl_nw_overlaps_(y.data,y.n,sizeof(float),pool->slots,slot_bytes)||
       bl_nw_overlaps_(x,k,elem,pool,sizeof(*pool))||
       bl_nw_overlaps_(y.data,y.n,sizeof(float),pool,sizeof(*pool))||
       bl_nw_overlaps_(x,k,elem,source,sizeof(*source))||
       bl_nw_overlaps_(y.data,y.n,sizeof(float),source,sizeof(*source))) {
        r.math=NW_INVALID_ARGUMENT;return r;
    }
    if(!y.n)return r;
    zero=alpha==0.0f||k==0;
    if(!zero) {
        if(!isfinite(weight_scale)||weight_scale<0.0f||
           (integer_x&&(!isfinite(x_scale)||x_scale<0.0f))) {
            r.math=NW_INVALID_ARGUMENT;return r;
        }
        zero=weight_scale==0.0f||(integer_x&&x_scale==0.0f);
    }
    if(zero) {
        for(size_t i=0;i<y.n;++i) {
            if(beta==0.0f)y.data[i]=0.0f;
            else y.data[i]*=beta;
        }
        r.rows_done=y.n;return r;
    }
    if(pool->block_size%k!=0u) {
        r.storage=BL_RANGE;return r;
    }
#if SIZE_MAX > INT64_MAX / 16384
    if(integer_x&&k>(size_t)(INT64_MAX/16384)) {
        r.math=NW_OVERFLOW;return r;
    }
#endif
    while(r.rows_done<y.n) {
        bl_lease l;
        nw_cmat_i8 a;
        nw_vec_f32 tile;
        const bl_hint hint={0,0};
        const size_t remaining=y.n-r.rows_done, per_block=pool->block_size/k;
        const size_t rows=remaining<per_block?remaining:per_block;
        const size_t offset=r.rows_done*k;
        r.storage=bl_acquire(pool,source,(uint64_t)offset,0,hint,&l);
        if(r.storage!=BL_OK)return r;
        /* Source cannot change during a call. Defend against an unexpected
         * lease length anyway; never give Numberwang an incomplete row. */
        if(l.length!=rows*k)r.storage=BL_RANGE;
        else {
            r.math=nw_cmat_i8_from_rowmajor(&a,(const nw_i8 *)l.data,rows,k);
            if(r.math==NW_OK)
                r.math=nw_vec_f32_from_span(&tile,y.data+r.rows_done,rows);
            if(r.math==NW_OK) {
                if(integer_x) {
                    const nw_cvec_i8 xv={(const nw_i8 *)x,k,1};
                    r.math=nw_gemv_i8_i8_f32(NW_NO_TRANS,alpha,a,weight_scale,xv,
                                             x_scale,beta,tile);
                } else {
                    const nw_cvec_f32 xv={(const float *)x,k,1};
                    r.math=nw_gemv_i8_f32(NW_NO_TRANS,alpha,a,weight_scale,xv,beta,tile);
                }
                if(r.math==NW_OK)r.rows_done+=rows;
            }
        }
        {
            bl_status released=bl_release(pool,&l);
            if(r.storage==BL_OK)r.storage=released;
        }
        if(r.storage!=BL_OK||r.math!=NW_OK)return r;
    }
    return r;
}

/* Synchronous y = alpha * scale * A * x + beta*y, streamed from source.
 * Source geometry is exactly y.n*x.n bytes, raw row-major INT8. All
 * nonempty x/y must be contiguous, backed by normally aligned C storage.
 * For active work the pool block size must contain an integral number of
 * whole rows (>= one); the final block may be short. No transposition or
 * other storage formats. Ordinary Ballast lifetime, serialization and
 * non-alias rules apply; x/y also must be disjoint from cache/metadata and
 * the callback context/backing. Source stays immutable while resident.
 * No hidden allocation or full dequant buffer. Every acquired lease is
 * released after synchronous CPU evaluation, including on error.
 * Invalid arguments fail before writing y; I/O failure commits only the
 * completed row prefix. Zero alpha, zero inner dimension or zero weight
 * scale skips storage I/O; beta zero is write-only. Empty y is a no-op
 * after geometry/alias validation. Thread safety: serialized per pool.
 */
static inline bl_nw_result bl_nw_gemv_i8_f32(bl_pool *pool,const bl_source *source,
                                            float alpha,float weight_scale,
                                            nw_cvec_f32 x,float beta,nw_vec_f32 y)
{
    return bl_nw_gemv_i8_(pool,source,alpha,weight_scale,x.data,x.n,sizeof(float),
                          x.stride,1.0f,0,beta,y);
}

/* Same contract as bl_nw_gemv_i8_f32, with caller-supplied quantized
 * activations and finite nonnegative x_scale. Exact int64 code dots and
 * Numberwang's binary64 scaling. No implicit quantization of activations.
 */
static inline bl_nw_result bl_nw_gemv_i8_i8_f32(bl_pool *pool,const bl_source *source,
                                               float alpha,float weight_scale,
                                               nw_cvec_i8 x,float x_scale,
                                               float beta,nw_vec_f32 y)
{
    return bl_nw_gemv_i8_(pool,source,alpha,weight_scale,x.data,x.n,sizeof(nw_i8),
                          x.stride,x_scale,1,beta,y);
}

#ifdef __cplusplus
}
#endif
#endif
