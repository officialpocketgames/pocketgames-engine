// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 14 round 6 item 7: how the video processor gets its output samples, and the lines it
// logs when that or ProcessOutput fails. Plain C (no Windows headers), so the host tests reach
// it; video_processor.c and color_convert.c supply the allocators and the log.

#ifndef VP_OUTPUT_H
#define VP_OUTPUT_H

#include <stddef.h>
#include <stdint.h>

typedef int32_t vpo_hr;   /* HRESULT */

struct vpo_state
{
    int fallback;            /* the D3D allocator failed: system-memory samples from now on */
    int alloc_logged, fallback_logged, output_logged;
};

struct vpo_ops
{
    vpo_hr (*d3d_sample)( void *ctx, void **sample );      /* init the D3D allocator once, allocate */
    vpo_hr (*system_sample)( void *ctx, void **sample );   /* a system-memory sample */
    void (*log)( void *ctx, const char *line );
};

struct vpo_info
{
    int device_manager;      /* a D3D device manager was set */
    int shared;              /* MF_SA_D3D11_SHARED or MF_SA_D3D11_SHARED_WITHOUT_MUTEX */
    unsigned int samples;    /* MF_SA_MINIMUM_OUTPUT_SAMPLE_COUNT */
};

/* an output sample for ProcessOutput: from the D3D allocator, or system memory after it failed
 * (the failure and the fallback are logged once each) */
vpo_hr vpo_output_sample( struct vpo_state *s, const struct vpo_ops *ops, void *ctx, const struct vpo_info *info,
                          void **sample );
/* the first failed ProcessOutput result is logged ("need more input" and "stream change" are
 * not failures) */
void vpo_output_result( struct vpo_state *s, const struct vpo_ops *ops, void *ctx, const char *who, vpo_hr hr );
/* a new device manager: try the D3D allocator again */
static inline void vpo_reset( struct vpo_state *s ) { s->fallback = 0; }

/* ---------------------------------------------------------------- round 6 item 8 */

/* How the program reads the processor's output samples: the first call of each kind, once per
 * transform, with its result. */
struct vpo_guid { uint32_t data1; uint16_t data2, data3; uint8_t data4[8]; };   /* a GUID's layout */

enum vpo_read
{
    VPO_READ_GET_BUFFER,     /* IMFSample::GetBufferByIndex (index) */
    VPO_READ_CONTIGUOUS,     /* IMFSample::ConvertToContiguousBuffer */
    VPO_READ_GET_RESOURCE,   /* IMFDXGIBuffer::GetResource (iid) */
    VPO_READ_SUBRESOURCE,    /* IMFDXGIBuffer::GetSubresourceIndex (index) */
    VPO_READ_LOCK,           /* IMFMediaBuffer::Lock (a: max length, b: current length) */
    VPO_READ_LOCK2D,         /* IMF2DBuffer::Lock2D (pitch) */
    VPO_READ_LOCK2DSIZE,     /* IMF2DBuffer2::Lock2DSize (a: flags, b: length, pitch) */
    VPO_READ_COUNT
};

struct vpo_reads { volatile int32_t logged[VPO_READ_COUNT]; };

struct vpo_read_args
{
    uint32_t index;
    const struct vpo_guid *iid;
    uint32_t a, b;
    int32_t pitch;
};

/* "{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}", plus " (name)" for the interfaces programs ask
 * GetResource for */
void vpo_format_iid( const struct vpo_guid *g, char *buf, size_t size );
/* logs the line of `what` the first time per transform; d3d: the sample came from the D3D
 * allocator (else the system-memory fallback) */
void vpo_log_read( struct vpo_reads *r, const struct vpo_ops *ops, void *ctx, enum vpo_read what, int d3d,
                   vpo_hr hr, const struct vpo_read_args *args );

#endif /* VP_OUTPUT_H */
