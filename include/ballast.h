/*
 * ballast.h -- bounded out-of-core buffer residency.
 * SPDX-License-Identifier: MIT
 * Define BALLAST_IMPLEMENTATION in exactly one C99/C11 translation unit.
 */
#ifndef BALLAST_H_INCLUDED
#define BALLAST_H_INCLUDED
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define BALLAST_VERSION_MAJOR 0
#define BALLAST_VERSION_MINOR 2
#define BALLAST_VERSION_PATCH 0

typedef enum bl_status {
    BL_OK=0, BL_ARGUMENT, BL_RANGE, BL_BUSY, BL_READONLY, BL_IO, BL_LIMIT
} bl_status;
/* Callbacks transfer exactly n bytes starting at offset, or return non-OK.
 * Failed writes may be partial; dirty resident bytes remain authoritative.
 * Callbacks borrow data only during invocation, must not reenter the pool.
 * Reads/writes must use stable storage; no concurrent external modifications. */
typedef bl_status (*bl_read_fn)(void *, uint64_t, void *, size_t);
typedef bl_status (*bl_write_fn)(void *, uint64_t, const void *, size_t);
typedef struct bl_source {
    uint64_t size;
    void *ctx;
    bl_read_fn read;
    bl_write_fn write; /* NULL = read-only */
} bl_source;
/* Source identity is its address. Keep source and backing storage valid and
 * unchanged until successfully detached from every pool. Different sources
 * must not alias overlapping writable backing ranges. */
typedef struct bl_hint {
    uint64_t next_use; /* 0 = unknown; greater = farther in future */
    uint32_t priority; /* higher = preferentially retained */
} bl_hint;
typedef struct bl_slot {
    const bl_source *source;
    uint64_t offset, stamp, generation;
    size_t length;
    bl_hint hint;
    unsigned pinned, dirty;
} bl_slot;
typedef struct bl_stats {
    uint64_t hits, misses, evictions, read_bytes, write_bytes;
    size_t resident_bytes, peak_bytes;
} bl_stats;
typedef struct bl_pool {
    unsigned char *arena;
    bl_slot *slots;
    size_t block_size, count;
    uint64_t clock, serial;
    bl_stats stats;
} bl_pool;
typedef struct bl_lease {
    const void *data; /* read access; expires on release */
    void *writable; /* non-NULL only for write acquisition */
    size_t length, slot;
    uint64_t generation;
    bl_pool *pool;
} bl_lease;

/* One block request. The request array, output leases and scratch must
 * be separate caller-owned arrays with n elements and ordinary alignment. */
typedef struct bl_request {
    const bl_source *source;
    uint64_t offset;
    unsigned write;
    bl_hint hint;
} bl_request;

/* Preflight a group: validates uniqueness, permissions, ranges, available
 * slots and generation budget without I/O or changing pool state.
 * This is not a reservation: serialize admission and acquisition. */
bl_status bl_admit(const bl_pool *p, const bl_request *req, size_t n);
/* Admit then acquire all requested blocks, protecting existing hits before
 * loading misses. On error no leases are published and no pins are retained;
 * successful writebacks/evictions/cache fills may remain. Caller scratch
 * is clobbered, out is unchanged on error. Writes become dirty only after
 * the entire group succeeds. n==0 succeeds with NULL arrays. */
bl_status bl_acquire_group(bl_pool *p, const bl_request *req, size_t n,
                           bl_lease *out, bl_lease *scratch);

/* Caller owns pool, slots and arena, which must be disjoint and valid for
 * pool lifetime. Arena >= count*block_size bytes, alignment chosen by caller
 * (block size must preserve required alignment). No internal allocations.
 * Serialized access only; do not reinitialize with outstanding leases.
 * Arena bytes are charged at initialization, including unused slots. */
bl_status bl_init(bl_pool *p, void *arena, size_t arena_bytes,
                  bl_slot *slots, size_t count, size_t block_size);
/* Acquire exactly one aligned block (short final block allowed). Exclusive
 * lease, even for readers; release after CPU/GPU use actually completes.
 * Write acquisition requires write callback, loads old bytes and marks dirty.
 * On error out is unchanged. A failed load may evict a clean/flushable page.
 * No concurrent requests or overlap with pool storage. */
bl_status bl_acquire(bl_pool *p, const bl_source *source, uint64_t offset,
                     unsigned write, bl_hint hint, bl_lease *out);
/* Invalidate lease on success. Do not copy/retain lease after release.
 * Stale generation or wrong pool is rejected; never frees caller storage. */
bl_status bl_release(bl_pool *p, bl_lease *lease);
/* Flush unpinned dirty blocks. BL_BUSY if a selected dirty block is pinned.
 * I/O failure preserves dirty bytes; earlier successful writes stay committed.
 * Passing NULL source selects all sources. Not a durability/fsync guarantee. */
bl_status bl_flush(bl_pool *p, const bl_source *source);
/* Flush and remove all blocks for source, or all if NULL. Pinned blocks
 * prevent any detach; failed flush leaves cache identities intact. */
bl_status bl_detach(bl_pool *p, const bl_source *source);
/* Synchronous prefetch: best effort cache fill, no permanent pin.
 * Does not bypass budget. Async execution belongs above this serialized core. */
bl_status bl_prefetch(bl_pool *p, const bl_source *source, uint64_t offset,
                      bl_hint hint);
const char *bl_status_string(bl_status s);
#ifdef __cplusplus
}
#endif
#endif

#if defined(BALLAST_IMPLEMENTATION) && !defined(BALLAST_IMPLEMENTATION_INCLUDED)
#define BALLAST_IMPLEMENTATION_INCLUDED
#include <string.h>

static void bl_add_(uint64_t *v, uint64_t n)
{
    *v = n > UINT64_MAX-*v ? UINT64_MAX : *v+n;
}
static unsigned char *bl_data_(bl_pool *p, size_t i)
{
    return p->arena+i*p->block_size;
}
bl_status bl_init(bl_pool *p, void *arena, size_t bytes, bl_slot *slots,
                  size_t count, size_t block_size)
{
    if (!p || !arena || !slots || !count || !block_size) return BL_ARGUMENT;
    if (count>bytes/block_size || count>SIZE_MAX/sizeof(*slots)) return BL_RANGE;
    memset(slots,0,count*sizeof(*slots));
    memset(p,0,sizeof(*p));
    p->arena=(unsigned char *)arena;
    p->slots=slots; p->count=count; p->block_size=block_size;
    return BL_OK;
}
static bl_status bl_write_(bl_pool *p, size_t i)
{
    bl_slot *s=&p->slots[i];
    bl_status rc;
    if (!s->dirty) return BL_OK;
    if (s->pinned) return BL_BUSY;
    rc=s->source->write(s->source->ctx,s->offset,bl_data_(p,i),s->length);
    if (rc!=BL_OK) return rc;
    s->dirty=0;
    bl_add_(&p->stats.write_bytes,(uint64_t)s->length);
    return BL_OK;
}
static void bl_remove_(bl_pool *p, size_t i)
{
    if (p->slots[i].source) {
        p->stats.resident_bytes-=p->block_size;
        memset(&p->slots[i],0,sizeof(p->slots[i]));
    }
}
/* Prefer lower priority; with comparable known next-use hints, farthest first.
 * Unknown hints are evicted before known hints, then LRU breaks ties. */
static int bl_victim_(const bl_slot *a, const bl_slot *b)
{
    if (a->hint.priority!=b->hint.priority) return a->hint.priority<b->hint.priority;
    if ((a->hint.next_use==0)!=(b->hint.next_use==0)) return a->hint.next_use==0;
    if (a->hint.next_use!=0 && b->hint.next_use!=0 &&
        a->hint.next_use!=b->hint.next_use) return a->hint.next_use>b->hint.next_use;
    return a->stamp<b->stamp;
}
bl_status bl_acquire(bl_pool *p, const bl_source *src, uint64_t off,
                     unsigned write, bl_hint hint, bl_lease *out)
{
    size_t i,hit=SIZE_MAX,empty=SIZE_MAX,victim=SIZE_MAX,n;
    bl_slot *s;
    bl_status rc;
    uint64_t remain;
    if (!p || !p->slots || !p->block_size || !src || !src->read || !out || write>1)
        return BL_ARGUMENT;
    if (write && !src->write) return BL_READONLY;
    if (off>=src->size || off%(uint64_t)p->block_size) return BL_RANGE;
    if (p->serial==UINT64_MAX || p->clock==UINT64_MAX) return BL_LIMIT;
    remain=src->size-off;
    n=remain<(uint64_t)p->block_size?(size_t)remain:p->block_size;
    for(i=0;i<p->count;i++) {
        s=&p->slots[i];
        if(s->source==src && s->offset==off) { hit=i; break; }
        if(!s->source) { if(empty==SIZE_MAX) empty=i; continue; }
        if(!s->pinned && (victim==SIZE_MAX || bl_victim_(s,&p->slots[victim])))
            victim=i;
    }
    if(hit!=SIZE_MAX) {
        i=hit; s=&p->slots[i];
        if(s->pinned) return BL_BUSY;
        bl_add_(&p->stats.hits,1);
    } else {
        i=empty!=SIZE_MAX?empty:victim;
        if(i==SIZE_MAX) return BL_BUSY;
        bl_add_(&p->stats.misses,1);
        s=&p->slots[i];
        if(s->source) {
            rc=bl_write_(p,i); if(rc!=BL_OK) return rc;
            bl_remove_(p,i); bl_add_(&p->stats.evictions,1);
        }
        rc=src->read(src->ctx,off,bl_data_(p,i),n);
        if(rc!=BL_OK) return rc;
        s->source=src; s->offset=off; s->length=n;
        p->stats.resident_bytes+=p->block_size;
        if(p->stats.resident_bytes>p->stats.peak_bytes)
            p->stats.peak_bytes=p->stats.resident_bytes;
        bl_add_(&p->stats.read_bytes,(uint64_t)n);
    }
    s->stamp=++p->clock; s->generation=++p->serial;
    s->hint=hint; s->pinned=1;
    if(write) s->dirty=1;
    out->data=bl_data_(p,i); out->writable=write?bl_data_(p,i):NULL;
    out->length=n; out->slot=i; out->generation=s->generation; out->pool=p;
    return BL_OK;
}
static size_t bl_find_(const bl_pool *p,const bl_source *src,uint64_t off)
{
    size_t i;
    for(i=0;i<p->count;i++)
        if(p->slots[i].source==src && p->slots[i].offset==off) return i;
    return SIZE_MAX;
}
bl_status bl_admit(const bl_pool *p,const bl_request *r,size_t n)
{
    size_t i,j,available=0;
    if(!p || !p->slots || !p->block_size || (n && !r)) return BL_ARGUMENT;
    if(n>p->count) return BL_BUSY;
    if(n>UINT64_MAX-p->serial || n>UINT64_MAX-p->clock) return BL_LIMIT;
    for(i=0;i<p->count;i++) if(!p->slots[i].pinned) ++available;
    for(i=0;i<n;i++) {
        const bl_source *s=r[i].source;
        if(!s || !s->read || r[i].write>1) return BL_ARGUMENT;
        if(r[i].write && !s->write) return BL_READONLY;
        if(r[i].offset>=s->size || r[i].offset%(uint64_t)p->block_size)
            return BL_RANGE;
        for(j=0;j<i;j++)
            if(r[j].source==s && r[j].offset==r[i].offset) return BL_ARGUMENT;
        j=bl_find_(p,s,r[i].offset);
        if(j!=SIZE_MAX && p->slots[j].pinned) return BL_BUSY;
    }
    return n<=available?BL_OK:BL_BUSY;
}
bl_status bl_acquire_group(bl_pool *p,const bl_request *r,size_t n,
                           bl_lease *out,bl_lease *scratch)
{
    size_t i;
    unsigned pass;
    bl_status rc;
    if(n>SIZE_MAX/sizeof(*scratch)) return BL_RANGE;
    if(n && (!out || !scratch || out==scratch)) return BL_ARGUMENT;
    rc=bl_admit(p,r,n); if(rc!=BL_OK || !n) return rc;
    memset(scratch,0,n*sizeof(*scratch));
    /* First pin every hit. A miss can then never evict a future hit. */
    for(pass=0;pass<2;pass++) for(i=0;i<n;i++) {
        if(scratch[i].pool) continue;
        if(pass==0 && bl_find_(p,r[i].source,r[i].offset)==SIZE_MAX) continue;
        rc=bl_acquire(p,r[i].source,r[i].offset,0,r[i].hint,&scratch[i]);
        if(rc!=BL_OK) {
            size_t j;
            for(j=0;j<n;j++) if(scratch[j].pool) (void)bl_release(p,&scratch[j]);
            return rc;
        }
    }
    for(i=0;i<n;i++) {
        if(r[i].write) {
            p->slots[scratch[i].slot].dirty=1;
            scratch[i].writable=bl_data_(p,scratch[i].slot);
        }
        out[i]=scratch[i];
        memset(&scratch[i],0,sizeof(scratch[i]));
    }
    return BL_OK;
}
bl_status bl_release(bl_pool *p, bl_lease *l)
{
    bl_slot *s;
    if(!p || !l || l->pool!=p || l->slot>=p->count) return BL_ARGUMENT;
    s=&p->slots[l->slot];
    if(!s->pinned || s->generation!=l->generation) return BL_ARGUMENT;
    s->pinned=0; memset(l,0,sizeof(*l)); return BL_OK;
}
bl_status bl_flush(bl_pool *p, const bl_source *src)
{
    size_t i; bl_status rc;
    if(!p || !p->slots) return BL_ARGUMENT;
    for(i=0;i<p->count;i++)
        if(p->slots[i].source && (!src || src==p->slots[i].source)) {
            rc=bl_write_(p,i); if(rc!=BL_OK) return rc;
        }
    return BL_OK;
}
bl_status bl_detach(bl_pool *p, const bl_source *src)
{
    size_t i; bl_status rc;
    if(!p || !p->slots) return BL_ARGUMENT;
    for(i=0;i<p->count;i++)
        if(p->slots[i].source && (!src || src==p->slots[i].source) && p->slots[i].pinned)
            return BL_BUSY;
    rc=bl_flush(p,src); if(rc!=BL_OK) return rc;
    for(i=0;i<p->count;i++)
        if(p->slots[i].source && (!src || src==p->slots[i].source)) bl_remove_(p,i);
    return BL_OK;
}
bl_status bl_prefetch(bl_pool *p, const bl_source *src, uint64_t off, bl_hint hint)
{
    bl_lease l;
    bl_status s=bl_acquire(p,src,off,0,hint,&l);
    return s==BL_OK?bl_release(p,&l):s;
}
const char *bl_status_string(bl_status s)
{
    switch(s) {
    case BL_OK:return "ok"; case BL_ARGUMENT:return "invalid argument";
    case BL_RANGE:return "out of range"; case BL_BUSY:return "no unpinned block";
    case BL_READONLY:return "read-only source"; case BL_IO:return "I/O failure";
    case BL_LIMIT:return "counter limit"; default:return "unknown status";
    }
}
#endif
