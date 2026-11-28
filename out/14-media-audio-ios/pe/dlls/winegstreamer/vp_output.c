// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 14 round 6 item 7: the video processor's output samples and failure lines (vp_output.h).

#include <stdio.h>
#include <string.h>

#include "vp_output.h"

#define VPO_FAILED(hr) ((hr) < 0)
#define VPO_NEED_MORE_INPUT ((vpo_hr)0xc00d6d72)   /* MF_E_TRANSFORM_NEED_MORE_INPUT */
#define VPO_STREAM_CHANGE ((vpo_hr)0xc00d6d61)     /* MF_E_TRANSFORM_STREAM_CHANGE */

vpo_hr vpo_output_sample( struct vpo_state *s, const struct vpo_ops *ops, void *ctx, const struct vpo_info *info,
                          void **sample )
{
    char line[200];
    vpo_hr hr;

    *sample = NULL;
    if (!s->fallback)
    {
        if (!VPO_FAILED( hr = ops->d3d_sample( ctx, sample ) )) return hr;
        if (!s->alloc_logged)
        {
            s->alloc_logged = 1;
            snprintf( line, sizeof(line), "[wg-transform] video processor: output sample allocation failed 0x%08x "
                      "(D3D device manager %s, shared %s, samples %u)", (unsigned int)hr,
                      info->device_manager ? "yes" : "no", info->shared ? "yes" : "no", info->samples );
            ops->log( ctx, line );
        }
        s->fallback = 1;
        if (!s->fallback_logged)
        {
            s->fallback_logged = 1;
            ops->log( ctx, "[wg-transform] video processor: D3D output samples failed; using system memory" );
        }
        *sample = NULL;
    }
    return ops->system_sample( ctx, sample );
}

void vpo_output_result( struct vpo_state *s, const struct vpo_ops *ops, void *ctx, const char *who, vpo_hr hr )
{
    char line[160];

    if (!VPO_FAILED( hr ) || hr == VPO_NEED_MORE_INPUT || hr == VPO_STREAM_CHANGE || s->output_logged) return;
    s->output_logged = 1;
    snprintf( line, sizeof(line), "[wg-transform] %s: ProcessOutput failed 0x%08x", who, (unsigned int)hr );
    ops->log( ctx, line );
}

/* ---------------------------------------------------------------- round 6 item 8 */

static const struct { struct vpo_guid iid; const char *name; } known_iids[] =
{
    /* from Wine 11.4's include/d3d11.idl, dxgi.idl, dxgi1_2.idl, unknwn.idl */
    { { 0x6f15aaf2, 0xd208, 0x4e89, { 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c } }, "ID3D11Texture2D" },
    { { 0xdc8e63f3, 0xd12b, 0x4952, { 0xb4, 0x7b, 0x5e, 0x45, 0x02, 0x6a, 0x86, 0x2d } }, "ID3D11Resource" },
    { { 0x035f3ab4, 0x482e, 0x4e50, { 0xb4, 0x1f, 0x8a, 0x7f, 0x8b, 0xd8, 0x96, 0x0b } }, "IDXGIResource" },
    { { 0x30961379, 0x4609, 0x4a41, { 0x99, 0x8e, 0x54, 0xfe, 0x56, 0x7e, 0xe0, 0xc1 } }, "IDXGIResource1" },
    { { 0xcafcb56c, 0x6ac3, 0x4889, { 0xbf, 0x47, 0x9e, 0x23, 0xbb, 0xd2, 0x60, 0xec } }, "IDXGISurface" },
    { { 0x4ae63092, 0x6327, 0x4c1b, { 0x80, 0xae, 0xbf, 0xe1, 0x2e, 0xa3, 0x2b, 0x86 } }, "IDXGISurface1" },
    { { 0xaba496dd, 0xb617, 0x4cb8, { 0xa8, 0x66, 0xbc, 0x44, 0xd7, 0xeb, 0x1f, 0xa2 } }, "IDXGISurface2" },
    { { 0x00000000, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } }, "IUnknown" },
};

void vpo_format_iid( const struct vpo_guid *g, char *buf, size_t size )
{
    unsigned int i;
    int n;

    if (!g)
    {
        snprintf( buf, size, "(null)" );
        return;
    }
    n = snprintf( buf, size, "{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", (unsigned int)g->data1,
                  g->data2, g->data3, g->data4[0], g->data4[1], g->data4[2], g->data4[3], g->data4[4],
                  g->data4[5], g->data4[6], g->data4[7] );
    for (i = 0; i < sizeof(known_iids) / sizeof(known_iids[0]); i++)
    {
        const struct vpo_guid *k = &known_iids[i].iid;
        if (k->data1 == g->data1 && k->data2 == g->data2 && k->data3 == g->data3 &&
            !memcmp( k->data4, g->data4, 8 ))
        {
            if (n > 0 && (size_t)n < size) snprintf( buf + n, size - n, " (%s)", known_iids[i].name );
            break;
        }
    }
}

void vpo_log_read( struct vpo_reads *r, const struct vpo_ops *ops, void *ctx, enum vpo_read what, int d3d,
                   vpo_hr hr, const struct vpo_read_args *a )
{
    char line[300], iid[96];
    const char *from = d3d ? "D3D allocator sample" : "system-memory sample";
    const char *head = "[wg-transform] video processor output:";
    unsigned int res = (unsigned int)hr;

    if ((unsigned int)what >= VPO_READ_COUNT || __atomic_exchange_n( &r->logged[what], 1, __ATOMIC_RELAXED )) return;
    switch (what)
    {
    case VPO_READ_GET_BUFFER:
        snprintf( line, sizeof(line), "%s IMFSample::GetBufferByIndex(%u) 0x%08x (%s)", head, a->index, res, from );
        break;
    case VPO_READ_CONTIGUOUS:
        snprintf( line, sizeof(line), "%s IMFSample::ConvertToContiguousBuffer 0x%08x (%s)", head, res, from );
        break;
    case VPO_READ_GET_RESOURCE:
        vpo_format_iid( a->iid, iid, sizeof(iid) );
        snprintf( line, sizeof(line), "%s IMFDXGIBuffer::GetResource %s 0x%08x (%s)", head, iid, res, from );
        break;
    case VPO_READ_SUBRESOURCE:
        snprintf( line, sizeof(line), "%s IMFDXGIBuffer::GetSubresourceIndex 0x%08x index %u (%s)", head, res,
                  a->index, from );
        break;
    case VPO_READ_LOCK:
        snprintf( line, sizeof(line), "%s IMFMediaBuffer::Lock 0x%08x max %u current %u (%s)", head, res, a->a,
                  a->b, from );
        break;
    case VPO_READ_LOCK2D:
        snprintf( line, sizeof(line), "%s IMF2DBuffer::Lock2D 0x%08x pitch %d (%s)", head, res, a->pitch, from );
        break;
    default:
        snprintf( line, sizeof(line), "%s IMF2DBuffer2::Lock2DSize flags %#x 0x%08x pitch %d length %u (%s)", head,
                  a->a, res, a->pitch, a->b, from );
        break;
    }
    ops->log( ctx, line );
}
