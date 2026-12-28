/* POSIX borrowed file descriptor adapter. Compile with
 * -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64 before any headers.
 * The caller opens/closes the fd, ensures a stable file size and optionally
 * calls fsync for durability. Do not use O_APPEND or overlapping writers. */
#ifndef BALLAST_POSIX_H_INCLUDED
#define BALLAST_POSIX_H_INCLUDED
#include "ballast.h"
#include <unistd.h>
#include <errno.h>
#include <limits.h>
#include <sys/types.h>
typedef char bl_posix_off_t_must_be_64_bits[(sizeof(off_t)>=8)?1:-1];
typedef struct bl_posix_file { int fd; uint64_t base; } bl_posix_file;
static inline bl_status bl_posix_read(void *ctx,uint64_t off,void *dst,size_t n)
{
    bl_posix_file *f=(bl_posix_file *)ctx;
    unsigned char *p=(unsigned char *)dst;
    if(!f || f->base>(uint64_t)INT64_MAX || off>(uint64_t)INT64_MAX-f->base ||
       n>(uint64_t)INT64_MAX-f->base-off) return BL_RANGE;
    off+=f->base;
    while(n) {
        size_t k=n>(size_t)SSIZE_MAX?(size_t)SSIZE_MAX:n;
        ssize_t got=pread(f->fd,p,k,(off_t)off);
        if(got<0 && errno==EINTR) continue;
        if(got<=0) return BL_IO;
        p+=(size_t)got; n-=(size_t)got; off+=(uint64_t)got;
    }
    return BL_OK;
}
static inline bl_status bl_posix_write(void *ctx,uint64_t off,const void *src,size_t n)
{
    bl_posix_file *f=(bl_posix_file *)ctx;
    const unsigned char *p=(const unsigned char *)src;
    if(!f || f->base>(uint64_t)INT64_MAX || off>(uint64_t)INT64_MAX-f->base ||
       n>(uint64_t)INT64_MAX-f->base-off) return BL_RANGE;
    off+=f->base;
    while(n) {
        size_t k=n>(size_t)SSIZE_MAX?(size_t)SSIZE_MAX:n;
        ssize_t got=pwrite(f->fd,p,k,(off_t)off);
        if(got<0 && errno==EINTR) continue;
        if(got<=0) return BL_IO;
        p+=(size_t)got; n-=(size_t)got; off+=(uint64_t)got;
    }
    return BL_OK;
}
#endif
