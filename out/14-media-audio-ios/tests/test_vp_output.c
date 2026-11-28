// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the MYIOSDECK author
//
// Spec 14 round 6 item 7: the video processor's output samples (pe/dlls/winegstreamer/
// vp_output.c) with a fake D3D allocator that fails: the allocation and fallback lines once,
// system-memory samples (output still produced) from then on, a reset after a new device
// manager, and the first failed ProcessOutput result.

#include <string.h>

#include "check.h"
#include "vp_output.h"

struct fake
{
    int d3d_calls, system_calls;
    vpo_hr d3d_result;
    char lines[8][200];
    int nlines;
    int d3d_sample, system_sample;   /* what the samples point at */
};

static vpo_hr fake_d3d( void *ctx, void **sample )
{
    struct fake *f = ctx;

    f->d3d_calls++;
    if (f->d3d_result < 0) return f->d3d_result;
    *sample = &f->d3d_sample;
    return 0;
}

static vpo_hr fake_system( void *ctx, void **sample )
{
    struct fake *f = ctx;

    f->system_calls++;
    *sample = &f->system_sample;
    return 0;
}

static void fake_log( void *ctx, const char *line )
{
    struct fake *f = ctx;

    if (f->nlines < 8) snprintf( f->lines[f->nlines++], sizeof(f->lines[0]), "%s", line );
}

static const struct vpo_ops ops = { fake_d3d, fake_system, fake_log };

int main( void )
{
    struct vpo_info info = { 1, 1, 6 };
    struct vpo_state s;
    struct fake f;
    void *sample;
    int i;

    /* the D3D allocator works: its samples, nothing logged */
    memset( &s, 0, sizeof(s) );
    memset( &f, 0, sizeof(f) );
    CHECK_INT( vpo_output_sample( &s, &ops, &f, &info, &sample ), 0 );
    CHECK( sample == &f.d3d_sample );
    CHECK_INT( f.nlines, 0 );

    /* it fails (shared textures refused): both lines once, system memory, and it stays so */
    memset( &s, 0, sizeof(s) );
    memset( &f, 0, sizeof(f) );
    f.d3d_result = (vpo_hr)0x80070057;   /* E_INVALIDARG */
    for (i = 0; i < 5; i++)
    {
        CHECK_INT( vpo_output_sample( &s, &ops, &f, &info, &sample ), 0 );
        CHECK( sample == &f.system_sample );   /* output still produced */
    }
    CHECK_INT( f.d3d_calls, 1 );
    CHECK_INT( f.system_calls, 5 );
    CHECK_INT( f.nlines, 2 );
    CHECK( !strcmp( f.lines[0], "[wg-transform] video processor: output sample allocation failed 0x80070057 "
                                "(D3D device manager yes, shared yes, samples 6)" ) );
    CHECK( !strcmp( f.lines[1], "[wg-transform] video processor: D3D output samples failed; using system memory" ) );

    /* a new device manager tries D3D again; the lines aren't repeated for this transform */
    vpo_reset( &s );
    CHECK_INT( vpo_output_sample( &s, &ops, &f, &info, &sample ), 0 );
    CHECK_INT( f.d3d_calls, 2 );
    CHECK( sample == &f.system_sample );
    CHECK_INT( f.nlines, 2 );

    /* another transform logs its own lines */
    memset( &s, 0, sizeof(s) );
    info.device_manager = 1;
    info.shared = 0;
    info.samples = 2;
    CHECK_INT( vpo_output_sample( &s, &ops, &f, &info, &sample ), 0 );
    CHECK_INT( f.nlines, 4 );
    CHECK( !strcmp( f.lines[2], "[wg-transform] video processor: output sample allocation failed 0x80070057 "
                                "(D3D device manager yes, shared no, samples 2)" ) );

    /* ProcessOutput results: "need more input" and "stream change" aren't failures; the first
     * failure is logged once */
    memset( &s, 0, sizeof(s) );
    f.nlines = 0;
    vpo_output_result( &s, &ops, &f, "video processor", 0 );
    vpo_output_result( &s, &ops, &f, "video processor", (vpo_hr)0xc00d6d72 );
    vpo_output_result( &s, &ops, &f, "video processor", (vpo_hr)0xc00d6d61 );
    CHECK_INT( f.nlines, 0 );
    vpo_output_result( &s, &ops, &f, "colour converter", (vpo_hr)0x8007000e );
    vpo_output_result( &s, &ops, &f, "colour converter", (vpo_hr)0x80004005 );
    CHECK_INT( f.nlines, 1 );
    CHECK( !strcmp( f.lines[0], "[wg-transform] colour converter: ProcessOutput failed 0x8007000e" ) );

    /* round 6 item 8: how the program reads the output samples, each kind once per transform */
    {
        static const struct vpo_guid tex2d = { 0x6f15aaf2, 0xd208, 0x4e89, { 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c } };
        static const struct vpo_guid other = { 0x12345678, 0x9abc, 0xdef0, { 1, 2, 3, 4, 5, 6, 7, 8 } };
        static const char *const want[] =
        {
            "[wg-transform] video processor output: IMFSample::GetBufferByIndex(0) 0x00000000 (D3D allocator sample)",
            ("[wg-transform] video processor output: IMFDXGIBuffer::GetResource "
             "{6f15aaf2-d208-4e89-9ab4-489535d34f9c} (ID3D11Texture2D) 0x80004002 (D3D allocator sample)"),
            "[wg-transform] video processor output: IMFDXGIBuffer::GetSubresourceIndex 0x00000000 index 3 (D3D allocator sample)",
            "[wg-transform] video processor output: IMFMediaBuffer::Lock 0x00000000 max 8294400 current 8294400 (system-memory sample)",
            "[wg-transform] video processor output: IMF2DBuffer::Lock2D 0x00000000 pitch -7680 (system-memory sample)",
            "[wg-transform] video processor output: IMF2DBuffer2::Lock2DSize flags 0x1 0x00000000 pitch 7680 length 8294400 (D3D allocator sample)",
            "[wg-transform] video processor output: IMFSample::ConvertToContiguousBuffer 0x8007000e (system-memory sample)",
        };
        struct vpo_reads reads, reads2;
        struct vpo_read_args a;
        char iid[96];

        memset( &reads, 0, sizeof(reads) );
        memset( &reads2, 0, sizeof(reads2) );
        f.nlines = 0;
        memset( &a, 0, sizeof(a) );
        vpo_log_read( &reads, &ops, &f, VPO_READ_GET_BUFFER, 1, 0, &a );
        a.index = 5;
        vpo_log_read( &reads, &ops, &f, VPO_READ_GET_BUFFER, 1, 0, &a );   /* once */
        a.iid = &tex2d;
        vpo_log_read( &reads, &ops, &f, VPO_READ_GET_RESOURCE, 1, (vpo_hr)0x80004002, &a );
        a.index = 3;
        vpo_log_read( &reads, &ops, &f, VPO_READ_SUBRESOURCE, 1, 0, &a );
        a.a = a.b = 8294400;
        vpo_log_read( &reads, &ops, &f, VPO_READ_LOCK, 0, 0, &a );
        a.pitch = -7680;
        vpo_log_read( &reads, &ops, &f, VPO_READ_LOCK2D, 0, 0, &a );
        a.a = 1;
        a.pitch = 7680;
        vpo_log_read( &reads, &ops, &f, VPO_READ_LOCK2DSIZE, 1, 0, &a );
        vpo_log_read( &reads, &ops, &f, VPO_READ_CONTIGUOUS, 0, (vpo_hr)0x8007000e, &a );
        CHECK_INT( f.nlines, 7 );
        for (i = 0; i < 7 && i < f.nlines; i++)
            if (strcmp( f.lines[i], want[i] )) { CHECK( 0 ); fprintf( stderr, "line %d: %s\n", i, f.lines[i] ); }
        /* another transform logs its own */
        vpo_log_read( &reads2, &ops, &f, VPO_READ_LOCK, 1, 0, &a );
        CHECK_INT( f.nlines, 8 );
        vpo_format_iid( &other, iid, sizeof(iid) );
        CHECK( !strcmp( iid, "{12345678-9abc-def0-0102-030405060708}" ) );
        vpo_format_iid( NULL, iid, sizeof(iid) );
        CHECK( !strcmp( iid, "(null)" ) );
    }

    return test_report( "test_vp_output" );
}
