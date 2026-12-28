/* SPDX-License-Identifier: MIT. Optional GGML discovery and byte staging.
 * API checked against ggml-org/ggml 1b7fc2e968acd728a254926a97e673ce375e0942.
 * Caller controls registry loading and backend lifetime. No GGML dependency
 * for the Ballast core. */
#ifndef BALLAST_GGML_H_INCLUDED
#define BALLAST_GGML_H_INCLUDED
#include "ballast.h"
#include "ggml-backend.h"
typedef struct bl_ggml_device {
    ggml_backend_dev_t device;
    const char *backend_name;
    struct ggml_backend_dev_props props;
    size_t alignment,max_buffer_bytes;
} bl_ggml_device;
/* Enumerate already registered devices (including CPU if registered).
 * Caller may call ggml_backend_load_all first, using trusted plugins.
 * Count and indexing require a stable registry; borrowed strings and
 * handles expire on registry unload. Out unchanged on error.
 * This reports snapshots, NOT guaranteed allocatable memory. */
static inline size_t bl_ggml_device_count(void)
{return ggml_backend_dev_count();}
static inline bl_status bl_ggml_device_at(size_t i,bl_ggml_device *out)
{
    bl_ggml_device d;ggml_backend_reg_t reg;ggml_backend_buffer_type_t buft;
    if(!out)return BL_ARGUMENT;
    if(i>=ggml_backend_dev_count())return BL_RANGE;
    d.device=ggml_backend_dev_get(i);
    if(!d.device)return BL_ARGUMENT;
    reg=ggml_backend_dev_backend_reg(d.device);
    buft=ggml_backend_dev_buffer_type(d.device);
    if(!reg||!buft)return BL_ARGUMENT;
    d.backend_name=ggml_backend_reg_name(reg);
    ggml_backend_dev_get_props(d.device,&d.props);
    d.alignment=ggml_backend_buft_get_alignment(buft);
    d.max_buffer_bytes=ggml_backend_buft_get_max_size(buft);
    *out=d;return BL_OK;
}
/* Synchronous raw-byte staging into an already allocated, contiguous,
 * non-view GGML tensor. Caller ensures matching encoding, tensor layout,
 * compatible block boundaries and backend synchronization. Pool metadata
 * must be serialized; valid exclusive lease stays pinned through return.
 * No allocation or conversion here. GGML's void setter does not expose
 * a recoverable backend error, so BL_OK reports checked dispatch only.
 * It is not an OOM shield for external GGML allocations or kernels. */
static inline bl_status bl_ggml_stage(const bl_pool *p,const bl_lease *l,
                                      size_t src_off,struct ggml_tensor *t,
                                      size_t dst_off,size_t bytes)
{
    size_t n;const bl_slot *s;
    if(!p||!l||l->pool!=p||!p->slots||!p->arena||l->slot>=p->count||
       !t||!t->buffer||!t->data||t->view_src||!ggml_is_contiguous(t))
        return BL_ARGUMENT;
    s=&p->slots[l->slot];
    if(!s->pinned||s->generation!=l->generation||l->length!=s->length||
       l->data!=p->arena+l->slot*p->block_size)return BL_ARGUMENT;
    n=ggml_nbytes(t);
    if(src_off>l->length||bytes>l->length-src_off||dst_off>n||bytes>n-dst_off)
        return BL_RANGE;
    if(bytes)ggml_backend_tensor_set(t,(const unsigned char *)l->data+src_off,dst_off,bytes);
    return BL_OK;
}
#endif
