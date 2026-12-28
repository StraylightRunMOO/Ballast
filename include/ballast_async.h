/* Optional POSIX pthread prefetch worker. SPDX-License-Identifier: MIT.
 * All foreground metadata accesses must hold the SAME caller-owned pool
 * mutex. Leased bytes may be used outside it until release. Queue storage,
 * pool, mutex and sources remain alive through successful shutdown + detach.
 * This adapter is not a real-time or nonblocking-lock guarantee. */
#ifndef BALLAST_ASYNC_H_INCLUDED
#define BALLAST_ASYNC_H_INCLUDED
#include "ballast.h"
#include <pthread.h>
typedef struct bl_async_task {
    const bl_source *source;
    uint64_t offset;
    bl_hint hint;
} bl_async_task;
typedef struct bl_async {
    bl_pool *pool;
    pthread_mutex_t *pool_lock;
    pthread_mutex_t queue_lock;
    pthread_cond_t ready;
    pthread_t thread;
    bl_async_task *queue;
    size_t capacity,head,count;
    unsigned stopping,started;
    uint64_t completed,failed;
    bl_status last_status;
} bl_async;

/* Internal worker: queue lock is never held while acquiring pool lock.
 * No async cancellation; shutdown drains queued tasks. */
static inline void *bl_async_worker_(void *arg)
{
    bl_async *a=(bl_async *)arg;
    for(;;) {
        bl_async_task t;
        bl_status rc;
        (void)pthread_mutex_lock(&a->queue_lock);
        while(!a->count && !a->stopping) (void)pthread_cond_wait(&a->ready,&a->queue_lock);
        if(!a->count && a->stopping) {
            (void)pthread_mutex_unlock(&a->queue_lock); return NULL;
        }
        t=a->queue[a->head];
        a->head=(a->head+1)%a->capacity; --a->count;
        (void)pthread_mutex_unlock(&a->queue_lock);
        (void)pthread_mutex_lock(a->pool_lock);
        rc=bl_prefetch(a->pool,t.source,t.offset,t.hint);
        (void)pthread_mutex_unlock(a->pool_lock);
        (void)pthread_mutex_lock(&a->queue_lock);
        if(a->completed<UINT64_MAX) ++a->completed;
        if(rc!=BL_OK && a->failed<UINT64_MAX) ++a->failed;
        a->last_status=rc;
        (void)pthread_mutex_unlock(&a->queue_lock);
    }
}
/* Start one worker; a, queue and mutex are disjoint, normally aligned.
 * Thread creation may allocate OS resources; error leaves no live worker. */
static inline bl_status bl_async_start(bl_async *a,bl_pool *p,
                                       pthread_mutex_t *pool_lock,
                                       bl_async_task *queue,size_t capacity)
{
    if(!a || !p || !pool_lock || !queue || !capacity ||
       capacity>SIZE_MAX/sizeof(*queue)) return BL_ARGUMENT;
    a->pool=p; a->pool_lock=pool_lock; a->queue=queue;
    a->capacity=capacity; a->head=0; a->count=0;
    a->stopping=0; a->started=0; a->completed=0; a->failed=0; a->last_status=BL_OK;
    if(pthread_mutex_init(&a->queue_lock,NULL)!=0) return BL_IO;
    if(pthread_cond_init(&a->ready,NULL)!=0) {
        (void)pthread_mutex_destroy(&a->queue_lock); return BL_IO;
    }
    if(pthread_create(&a->thread,NULL,bl_async_worker_,a)!=0) {
        (void)pthread_cond_destroy(&a->ready);
        (void)pthread_mutex_destroy(&a->queue_lock); return BL_IO;
    }
    a->started=1; return BL_OK;
}
/* Enqueue one prefetch: BL_BUSY if queue full, no implicit retry.
 * Call from producers only during active lifetime; do not race shutdown.
 * Capacity counts queued tasks, plus at most one worker task in flight. */
static inline bl_status bl_async_submit(bl_async *a,bl_async_task task)
{
    size_t tail;
    if(!a || !a->started || !task.source || !task.source->read) return BL_ARGUMENT;
    if(pthread_mutex_lock(&a->queue_lock)!=0) return BL_IO;
    if(a->count==a->capacity) {
        (void)pthread_mutex_unlock(&a->queue_lock); return BL_BUSY;
    }
    tail=a->count>=a->capacity-a->head?a->count-(a->capacity-a->head):a->head+a->count;
    a->queue[tail]=task; ++a->count;
    (void)pthread_cond_signal(&a->ready);
    (void)pthread_mutex_unlock(&a->queue_lock);
    return BL_OK;
}
/* Stop after draining. Caller must stop producers and not hold pool_lock.
 * After successful join, completed/failed/last_status are safe to inspect.
 * Sources can be detached afterward using the ordinary core API. */
static inline bl_status bl_async_stop(bl_async *a)
{
    if(!a || !a->started) return BL_ARGUMENT;
    if(pthread_mutex_lock(&a->queue_lock)!=0) return BL_IO;
    a->stopping=1;
    (void)pthread_cond_signal(&a->ready);
    (void)pthread_mutex_unlock(&a->queue_lock);
    if(pthread_join(a->thread,NULL)!=0) return BL_IO;
    a->started=0;
    (void)pthread_cond_destroy(&a->ready);
    (void)pthread_mutex_destroy(&a->queue_lock);
    return BL_OK;
}
#endif
