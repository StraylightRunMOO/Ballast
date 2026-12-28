/* Stream a real sparse 1 GiB file through a 16 MiB caller-owned arena.
 * No claims about actual disk bandwidth: sparse holes may be synthesized. */
#define BALLAST_IMPLEMENTATION
#include "ballast_posix.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define BLOCK (1024u*1024u)
#define COUNT 16u
int main(void)
{
    char path[]="/tmp/ballast-XXXXXX";
    int fd=mkstemp(path), rc=1;
    bl_posix_file file={fd,0};
    bl_source src={UINT64_C(1)<<30,&file,bl_posix_read,bl_posix_write};
    bl_pool p;
    bl_slot slots[COUNT];
    bl_hint h={0,0};
    unsigned char *arena=malloc((size_t)BLOCK*COUNT);
    uint64_t off, sum=0;
    if(fd<0) { free(arena); return 1; }
    if(unlink(path)!=0 || !arena || ftruncate(fd,(off_t)src.size)!=0 ||
       bl_init(&p,arena,(size_t)BLOCK*COUNT,slots,COUNT,BLOCK)!=BL_OK) goto done;
    for(off=0;off<src.size;off+=BLOCK) {
        bl_lease l;
        if(bl_acquire(&p,&src,off,1,h,&l)!=BL_OK) goto done;
        *(unsigned char *)l.writable=(unsigned char)(off/BLOCK%251u);
        if(bl_release(&p,&l)!=BL_OK) goto done;
    }
    if(bl_detach(&p,NULL)!=BL_OK) goto done;
    for(off=0;off<src.size;off+=BLOCK) {
        bl_lease l;
        if(bl_acquire(&p,&src,off,0,h,&l)!=BL_OK) goto done;
        if(*(const unsigned char *)l.data!=(unsigned char)(off/BLOCK%251u)) goto done;
        sum+=*(const unsigned char *)l.data;
        if(bl_release(&p,&l)!=BL_OK) goto done;
    }
    if(bl_detach(&p,NULL)!=BL_OK) goto done;
    printf("checksum=%llu; peak occupied=%zu bytes; logical=%llu bytes\n",
           (unsigned long long)sum,p.stats.peak_bytes,(unsigned long long)src.size);
    rc=0;
done:
    close(fd); free(arena); return rc;
}
