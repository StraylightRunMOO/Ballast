/* POSIX real-file streaming probe (read-only). No cold-cache assumption. */
#define BALLAST_IMPLEMENTATION
#include "ballast_posix.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#define BLOCK (1024u*1024u)
#define COUNT 16u
int main(int argc,char **argv)
{
    bl_pool p;bl_slot slots[COUNT];bl_posix_file f;bl_source src;
    struct stat st;struct timespec a,b;unsigned char *arena;
    uint64_t off=0,checksum=0;int rc=1;double seconds;
    if(argc!=2){fprintf(stderr,"usage: %s MODEL_OR_DATA_FILE\n",argv[0]);return 2;}
    f.fd=open(argv[1],O_RDONLY);f.base=0;
    if(f.fd<0){perror("open");return 1;}
    arena=malloc((size_t)BLOCK*COUNT);
    if(!arena||fstat(f.fd,&st)!=0||!S_ISREG(st.st_mode)||st.st_size<=0)goto done;
    src.size=(uint64_t)st.st_size;src.ctx=&f;src.read=bl_posix_read;src.write=NULL;
    if(bl_init(&p,arena,(size_t)BLOCK*COUNT,slots,COUNT,BLOCK)!=BL_OK||
       clock_gettime(CLOCK_MONOTONIC,&a)!=0)goto done;
    while(off<src.size) {
        bl_lease l;bl_hint h={0,0};
        if(bl_acquire(&p,&src,off,0,h,&l)!=BL_OK)goto done;
        checksum+=((const unsigned char *)l.data)[0];
        off+=l.length; /* also handles short final block without overflow */
        if(bl_release(&p,&l)!=BL_OK)goto done;
    }
    if(clock_gettime(CLOCK_MONOTONIC,&b)!=0||bl_detach(&p,NULL)!=BL_OK)goto done;
    seconds=(double)(b.tv_sec-a.tv_sec)+(double)(b.tv_nsec-a.tv_nsec)*1e-9;
    printf("bytes=%llu pool_peak=%zu misses=%llu checksum=%llu elapsed_s=%.6f",
           (unsigned long long)src.size,p.stats.peak_bytes,
           (unsigned long long)p.stats.misses,(unsigned long long)checksum,seconds);
    if(seconds>0.0)printf(" MiB/s=%.3f",(double)src.size/(1048576.0*seconds));
    puts(" (page-cache state unknown)");rc=0;
done:
    free(arena);close(f.fd);return rc;
}
