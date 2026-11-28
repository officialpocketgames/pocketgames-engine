/* Copyright 2022 Rémi Bernon for CodeWeavers
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

/* Changed for MYIOSDECK (2026, spec 14 round 6 items 7 and 8): ProcessOutput logs a failed
 * output sample allocation and the first failed result, falls back to system-memory output
 * samples when the D3D sample allocator fails, and logs how the program first reads its output
 * samples (vp_output.c). Upstream file: Wine 11.4. */

#include "gst_private.h"
#include "vp_output.h"

#include "mfapi.h"
#include "mferror.h"
#include "mfobjects.h"
#include "mftransform.h"
#include "wmcodecdsp.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(mfplat);
WINE_DECLARE_DEBUG_CHANNEL(winediag);

extern GUID MFVideoFormat_ABGR32;

static const GUID MF_XVP_PLAYBACK_MODE = { 0x3c5d293f, 0xad67, 0x4e29, { 0xaf, 0x12, 0xcf, 0x3e, 0x23, 0x8a, 0xcc, 0xe9 } };

static const GUID *const input_types[] =
{
    &MFVideoFormat_IYUV,
    &MFVideoFormat_YV12,
    &MFVideoFormat_NV12,
    &MFVideoFormat_420O,
    &MFVideoFormat_UYVY,
    &MFVideoFormat_YUY2,
    &MEDIASUBTYPE_P208,
    &MFVideoFormat_NV11,
    &MFVideoFormat_AYUV,
    &MFVideoFormat_ARGB32,
    &MFVideoFormat_RGB32,
    &MFVideoFormat_RGB24,
    &MFVideoFormat_I420,
    &MFVideoFormat_YVYU,
    &MFVideoFormat_RGB555,
    &MFVideoFormat_RGB565,
    &MFVideoFormat_RGB8,
    &MFVideoFormat_Y216,
    &MFVideoFormat_v410,
    &MFVideoFormat_Y41P,
    &MFVideoFormat_Y41T,
    &MFVideoFormat_Y42T,
};
static const GUID *const output_types[] =
{
    &MFVideoFormat_YUY2,
    &MFVideoFormat_IYUV,
    &MFVideoFormat_I420,
    &MFVideoFormat_NV12,
    &MFVideoFormat_RGB24,
    &MFVideoFormat_ARGB32,
    &MFVideoFormat_RGB32,
    &MFVideoFormat_YV12,
    &MFVideoFormat_AYUV,
    &MFVideoFormat_RGB555,
    &MFVideoFormat_RGB565,
    &MFVideoFormat_ABGR32,
};

struct video_processor
{
    IMFTransform IMFTransform_iface;
    LONG refcount;

    IMFAttributes *attributes;
    IMFAttributes *output_attributes;

    IMFMediaType *input_type;
    MFT_INPUT_STREAM_INFO input_info;
    IMFMediaType *output_type;
    MFT_OUTPUT_STREAM_INFO output_info;

    wg_transform_t wg_transform;
    struct wg_sample_queue *wg_sample_queue;

    IUnknown *device_manager;
    IMFVideoSampleAllocatorEx *allocator;
    IMFVideoSampleAllocatorEx *sys_allocator;   /* MYIOSDECK: system-memory samples after a D3D failure */
    struct vpo_state vpo;
    struct vp_read_log *read_log;               /* MYIOSDECK, round 6 item 8; never freed */
};

static void update_video_aperture(MFVideoInfo *input_info, MFVideoInfo *output_info)
{
    RECT input_rect, output_rect;

    get_mf_video_content_rect(input_info, &input_rect);
    get_mf_video_content_rect(output_info, &output_rect);

    if (!EqualRect(&input_rect, &output_rect))
    {
        FIXME("Mismatched content size %s vs %s\n", wine_dbgstr_rect(&input_rect),
                wine_dbgstr_rect(&output_rect));
    }

    input_info->MinimumDisplayAperture.OffsetX.value = input_rect.left;
    input_info->MinimumDisplayAperture.OffsetY.value = input_rect.top;
    input_info->MinimumDisplayAperture.Area.cx = input_rect.right - input_rect.left;
    input_info->MinimumDisplayAperture.Area.cy = input_rect.bottom - input_rect.top;
    output_info->MinimumDisplayAperture = input_info->MinimumDisplayAperture;
}

static HRESULT normalize_media_types(BOOL bottom_up, IMFMediaType **input_type, IMFMediaType **output_type)
{
    MFVIDEOFORMAT *input_format, *output_format;
    BOOL normalize_input, normalize_output;
    UINT32 size;
    HRESULT hr;

    normalize_input = FAILED(IMFMediaType_GetItem(*input_type, &MF_MT_DEFAULT_STRIDE, NULL));
    normalize_output = FAILED(IMFMediaType_GetItem(*output_type, &MF_MT_DEFAULT_STRIDE, NULL));

    if (FAILED(hr = MFCreateMFVideoFormatFromMFMediaType(*input_type, &input_format, &size)))
        return hr;
    if (FAILED(hr = MFCreateMFVideoFormatFromMFMediaType(*output_type, &output_format, &size)))
    {
        CoTaskMemFree(input_format);
        return hr;
    }

    if (bottom_up && normalize_input)
        input_format->videoInfo.VideoFlags |= MFVideoFlag_BottomUpLinearRep;
    if (bottom_up && normalize_output)
        output_format->videoInfo.VideoFlags |= MFVideoFlag_BottomUpLinearRep;

    update_video_aperture(&input_format->videoInfo, &output_format->videoInfo);

    if (FAILED(hr = MFCreateVideoMediaType(input_format, (IMFVideoMediaType **)input_type)))
        goto done;
    if (FAILED(hr = MFCreateVideoMediaType(output_format, (IMFVideoMediaType **)output_type)))
    {
        IMFMediaType_Release(*input_type);
        *input_type = NULL;
    }

done:
    CoTaskMemFree(input_format);
    CoTaskMemFree(output_format);
    return hr;
}

static HRESULT try_create_wg_transform(struct video_processor *impl)
{
    BOOL bottom_up = !impl->device_manager; /* when not D3D-enabled, the transform outputs bottom up RGB buffers */
    IMFMediaType *input_type = impl->input_type, *output_type = impl->output_type;
    struct wg_transform_attrs attrs = {0};
    HRESULT hr;

    if (impl->wg_transform)
    {
        wg_transform_destroy(impl->wg_transform);
        impl->wg_transform = 0;
    }

    if (FAILED(hr = normalize_media_types(bottom_up, &input_type, &output_type)))
        return hr;
    hr = wg_transform_create_mf(input_type, output_type, &attrs, &impl->wg_transform);
    IMFMediaType_Release(output_type);
    IMFMediaType_Release(input_type);

    return hr;
}

static UINT32 video_processor_sample_count(struct video_processor *processor)
{
    UINT32 count;

    if (FAILED(IMFAttributes_GetUINT32(processor->attributes, &MF_SA_MINIMUM_OUTPUT_SAMPLE_COUNT, &count)))
        count = 2;
    return count;
}

/* MYIOSDECK: one allocator in *slot, with the device manager (D3D) or without (system memory) */
static HRESULT video_processor_init_allocator(struct video_processor *processor, IUnknown *device_manager,
        IMFAttributes *attributes, IMFVideoSampleAllocatorEx **slot)
{
    IMFVideoSampleAllocatorEx *allocator;
    UINT32 count;
    HRESULT hr;

    if (*slot)
        return S_OK;

    if (FAILED(hr = MFCreateVideoSampleAllocatorEx(&IID_IMFVideoSampleAllocatorEx, (void **)&allocator)))
        return hr;
    count = video_processor_sample_count(processor);
    if (FAILED(hr = IMFVideoSampleAllocatorEx_SetDirectXManager(allocator, device_manager))
            || FAILED(hr = IMFVideoSampleAllocatorEx_InitializeSampleAllocatorEx(allocator, count, max(count + 2, 10),
            attributes, processor->output_type)))
    {
        IMFVideoSampleAllocatorEx_Release(allocator);
        return hr;
    }

    *slot = allocator;
    return S_OK;
}

static HRESULT video_processor_uninit_one(IMFVideoSampleAllocatorEx **slot)
{
    HRESULT hr;

    if (!*slot)
        return S_OK;

    if (SUCCEEDED(hr = IMFVideoSampleAllocatorEx_UninitializeSampleAllocator(*slot)))
        hr = IMFVideoSampleAllocatorEx_SetDirectXManager(*slot, NULL);
    IMFVideoSampleAllocatorEx_Release(*slot);
    *slot = NULL;

    return hr;
}

static HRESULT video_processor_uninit_allocator(struct video_processor *processor)
{
    HRESULT hr = video_processor_uninit_one(&processor->allocator), hr2;

    if (FAILED(hr2 = video_processor_uninit_one(&processor->sys_allocator)) && SUCCEEDED(hr))
        hr = hr2;
    return hr;
}

/* MYIOSDECK: the operations of vp_output.c */
static vpo_hr vpo_d3d_sample(void *ctx, void **sample)
{
    struct video_processor *processor = ctx;
    HRESULT hr;

    if (FAILED(hr = video_processor_init_allocator(processor, processor->device_manager,
            processor->output_attributes, &processor->allocator)))
        return hr;
    return IMFVideoSampleAllocatorEx_AllocateSample(processor->allocator, (IMFSample **)sample);
}

static vpo_hr vpo_system_sample(void *ctx, void **sample)
{
    struct video_processor *processor = ctx;
    HRESULT hr;

    if (FAILED(hr = video_processor_init_allocator(processor, NULL, NULL, &processor->sys_allocator)))
        return hr;
    return IMFVideoSampleAllocatorEx_AllocateSample(processor->sys_allocator, (IMFSample **)sample);
}

static void vpo_log(void *ctx, const char *line)
{
    MESSAGE("%s\n", line);
}

static const struct vpo_ops video_processor_vpo_ops = { vpo_d3d_sample, vpo_system_sample, vpo_log };

static void video_processor_vpo_info(struct video_processor *processor, struct vpo_info *info)
{
    UINT32 shared = 0, shared_nomutex = 0;

    if (processor->output_attributes)
    {
        IMFAttributes_GetUINT32(processor->output_attributes, &MF_SA_D3D11_SHARED, &shared);
        IMFAttributes_GetUINT32(processor->output_attributes, &MF_SA_D3D11_SHARED_WITHOUT_MUTEX, &shared_nomutex);
    }
    info->device_manager = !!processor->device_manager;
    info->shared = shared || shared_nomutex;
    info->samples = video_processor_sample_count(processor);
}

/* MYIOSDECK, spec 14 round 6 item 8: how the program reads the output samples. Each output
 * sample handed out (and each buffer the program then gets from it) is given a copy of its own
 * vtable in which the read calls go through a forwarder that logs the first call of each kind
 * per processor (vp_output.c). The objects stay mfplat's (no proxy, the same COM identity). The
 * copies and the per-processor log state are never freed: pooled samples outlive the processor.
 * The processor's own reads (inside wg_transform_read_mf) are not logged. */
enum vp_hook_kind { VP_HOOK_SAMPLE, VP_HOOK_BUFFER, VP_HOOK_2D, VP_HOOK_DXGI };

struct vp_read_log
{
    struct vpo_reads reads;
};

struct vp_hook
{
    union
    {
        IMFSampleVtbl sample;
        IMFMediaBufferVtbl buffer;
        IMF2DBuffer2Vtbl buffer2d;
        IMFDXGIBufferVtbl dxgi;
    } vtbl;                       /* first: an object's lpVtbl points at its hook */
    const void *orig;             /* the object's own vtable */
    struct vp_read_log *log;
    BOOL d3d;                     /* from the D3D allocator (else the system-memory fallback) */
    enum vp_hook_kind kind;
    struct vp_hook *next;
};

static SRWLOCK vp_hook_lock = SRWLOCK_INIT;
static struct vp_hook *vp_hooks;
static INIT_ONCE vp_tls_once = INIT_ONCE_STATIC_INIT;
static DWORD vp_inside_tls = TLS_OUT_OF_INDEXES;

static BOOL WINAPI vp_tls_init(INIT_ONCE *once, void *param, void **context)
{
    vp_inside_tls = TlsAlloc();
    return TRUE;
}

static void vp_set_inside(BOOL inside)
{
    InitOnceExecuteOnce(&vp_tls_once, vp_tls_init, NULL, NULL);
    if (vp_inside_tls != TLS_OUT_OF_INDEXES)
        TlsSetValue(vp_inside_tls, inside ? (void *)1 : NULL);
}

static BOOL vp_inside(void)
{
    DWORD error;
    BOOL inside;

    if (vp_inside_tls == TLS_OUT_OF_INDEXES)
        return FALSE;
    error = GetLastError();
    inside = !!TlsGetValue(vp_inside_tls);
    SetLastError(error);
    return inside;
}

static inline struct vp_hook *vp_hook_of(void *iface)
{
    return *(struct vp_hook **)iface;
}

static void vp_log_read(struct vp_hook *hook, enum vpo_read what, HRESULT hr, const struct vpo_read_args *args)
{
    vpo_log_read(&hook->log->reads, &video_processor_vpo_ops, NULL, what, hook->d3d, hr, args);
}

static void vp_hook_buffer(IMFMediaBuffer *buffer, struct vp_read_log *log, BOOL d3d);

static HRESULT WINAPI vp_sample_GetBufferByIndex(IMFSample *iface, DWORD index, IMFMediaBuffer **buffer)
{
    struct vp_hook *hook = vp_hook_of(iface);
    struct vpo_read_args args = {0};
    HRESULT hr = ((const IMFSampleVtbl *)hook->orig)->GetBufferByIndex(iface, index, buffer);

    if (!vp_inside())
    {
        args.index = index;
        vp_log_read(hook, VPO_READ_GET_BUFFER, hr, &args);
        if (SUCCEEDED(hr) && buffer && *buffer)
            vp_hook_buffer(*buffer, hook->log, hook->d3d);
    }
    return hr;
}

static HRESULT WINAPI vp_sample_ConvertToContiguousBuffer(IMFSample *iface, IMFMediaBuffer **buffer)
{
    struct vp_hook *hook = vp_hook_of(iface);
    struct vpo_read_args args = {0};
    HRESULT hr = ((const IMFSampleVtbl *)hook->orig)->ConvertToContiguousBuffer(iface, buffer);

    if (!vp_inside())
    {
        vp_log_read(hook, VPO_READ_CONTIGUOUS, hr, &args);
        if (SUCCEEDED(hr) && buffer && *buffer)
            vp_hook_buffer(*buffer, hook->log, hook->d3d);
    }
    return hr;
}

static HRESULT WINAPI vp_buffer_Lock(IMFMediaBuffer *iface, BYTE **data, DWORD *max_length, DWORD *current_length)
{
    struct vp_hook *hook = vp_hook_of(iface);
    struct vpo_read_args args = {0};
    HRESULT hr = ((const IMFMediaBufferVtbl *)hook->orig)->Lock(iface, data, max_length, current_length);

    if (!vp_inside())
    {
        if (SUCCEEDED(hr))
        {
            args.a = max_length ? *max_length : 0;
            args.b = current_length ? *current_length : 0;
        }
        vp_log_read(hook, VPO_READ_LOCK, hr, &args);
    }
    return hr;
}

static HRESULT WINAPI vp_2d_Lock2D(IMF2DBuffer2 *iface, BYTE **scanline0, LONG *pitch)
{
    struct vp_hook *hook = vp_hook_of(iface);
    struct vpo_read_args args = {0};
    HRESULT hr = ((const IMF2DBuffer2Vtbl *)hook->orig)->Lock2D(iface, scanline0, pitch);

    if (!vp_inside())
    {
        if (SUCCEEDED(hr) && pitch)
            args.pitch = *pitch;
        vp_log_read(hook, VPO_READ_LOCK2D, hr, &args);
    }
    return hr;
}

static HRESULT WINAPI vp_2d_Lock2DSize(IMF2DBuffer2 *iface, MF2DBuffer_LockFlags flags, BYTE **scanline0,
        LONG *pitch, BYTE **buffer_start, DWORD *buffer_length)
{
    struct vp_hook *hook = vp_hook_of(iface);
    struct vpo_read_args args = {0};
    HRESULT hr = ((const IMF2DBuffer2Vtbl *)hook->orig)->Lock2DSize(iface, flags, scanline0, pitch,
            buffer_start, buffer_length);

    if (!vp_inside())
    {
        args.a = flags;
        if (SUCCEEDED(hr))
        {
            args.pitch = pitch ? *pitch : 0;
            args.b = buffer_length ? *buffer_length : 0;
        }
        vp_log_read(hook, VPO_READ_LOCK2DSIZE, hr, &args);
    }
    return hr;
}

static HRESULT WINAPI vp_dxgi_GetResource(IMFDXGIBuffer *iface, REFIID riid, void **object)
{
    struct vp_hook *hook = vp_hook_of(iface);
    struct vpo_read_args args = {0};
    HRESULT hr = ((const IMFDXGIBufferVtbl *)hook->orig)->GetResource(iface, riid, object);

    if (!vp_inside())
    {
        args.iid = (const struct vpo_guid *)riid;
        vp_log_read(hook, VPO_READ_GET_RESOURCE, hr, &args);
    }
    return hr;
}

static HRESULT WINAPI vp_dxgi_GetSubresourceIndex(IMFDXGIBuffer *iface, UINT *index)
{
    struct vp_hook *hook = vp_hook_of(iface);
    struct vpo_read_args args = {0};
    HRESULT hr = ((const IMFDXGIBufferVtbl *)hook->orig)->GetSubresourceIndex(iface, index);

    if (!vp_inside())
    {
        if (SUCCEEDED(hr) && index)
            args.index = *index;
        vp_log_read(hook, VPO_READ_SUBRESOURCE, hr, &args);
    }
    return hr;
}

static size_t vp_vtbl_size(enum vp_hook_kind kind)
{
    switch (kind)
    {
    case VP_HOOK_SAMPLE: return sizeof(IMFSampleVtbl);
    case VP_HOOK_BUFFER: return sizeof(IMFMediaBufferVtbl);
    case VP_HOOK_2D: return sizeof(IMF2DBuffer2Vtbl);
    default: return sizeof(IMFDXGIBufferVtbl);
    }
}

/* points the interface's vtable at this processor's hook of its own vtable */
static void vp_patch(void *iface, enum vp_hook_kind kind, struct vp_read_log *log, BOOL d3d)
{
    const void **lpvtbl = iface;
    const void *orig;
    struct vp_hook *hook;

    AcquireSRWLockExclusive(&vp_hook_lock);
    orig = *lpvtbl;
    for (hook = vp_hooks; hook; hook = hook->next)
        if ((const void *)&hook->vtbl == orig)
        {
            orig = hook->orig;   /* already hooked (a pooled object): its own vtable */
            break;
        }
    for (hook = vp_hooks; hook; hook = hook->next)
        if (hook->orig == orig && hook->log == log && hook->d3d == d3d && hook->kind == kind)
            break;
    if (!hook && (hook = calloc(1, sizeof(*hook))))
    {
        memcpy(&hook->vtbl, orig, vp_vtbl_size(kind));
        switch (kind)
        {
        case VP_HOOK_SAMPLE:
            hook->vtbl.sample.GetBufferByIndex = vp_sample_GetBufferByIndex;
            hook->vtbl.sample.ConvertToContiguousBuffer = vp_sample_ConvertToContiguousBuffer;
            break;
        case VP_HOOK_BUFFER:
            hook->vtbl.buffer.Lock = vp_buffer_Lock;
            break;
        case VP_HOOK_2D:
            hook->vtbl.buffer2d.Lock2D = vp_2d_Lock2D;
            hook->vtbl.buffer2d.Lock2DSize = vp_2d_Lock2DSize;
            break;
        case VP_HOOK_DXGI:
            hook->vtbl.dxgi.GetResource = vp_dxgi_GetResource;
            hook->vtbl.dxgi.GetSubresourceIndex = vp_dxgi_GetSubresourceIndex;
            break;
        }
        hook->orig = orig;
        hook->log = log;
        hook->d3d = d3d;
        hook->kind = kind;
        hook->next = vp_hooks;
        vp_hooks = hook;
    }
    if (hook)
        *lpvtbl = &hook->vtbl;
    ReleaseSRWLockExclusive(&vp_hook_lock);
}

static void vp_hook_buffer(IMFMediaBuffer *buffer, struct vp_read_log *log, BOOL d3d)
{
    IMF2DBuffer2 *buffer2d;
    IMFDXGIBuffer *dxgi;

    vp_patch(buffer, VP_HOOK_BUFFER, log, d3d);
    if (SUCCEEDED(IMFMediaBuffer_QueryInterface(buffer, &IID_IMF2DBuffer2, (void **)&buffer2d)))
    {
        vp_patch(buffer2d, VP_HOOK_2D, log, d3d);
        IMF2DBuffer2_Release(buffer2d);
    }
    if (SUCCEEDED(IMFMediaBuffer_QueryInterface(buffer, &IID_IMFDXGIBuffer, (void **)&dxgi)))
    {
        vp_patch(dxgi, VP_HOOK_DXGI, log, d3d);
        IMFDXGIBuffer_Release(dxgi);
    }
}

static struct video_processor *impl_from_IMFTransform(IMFTransform *iface)
{
    return CONTAINING_RECORD(iface, struct video_processor, IMFTransform_iface);
}

static HRESULT WINAPI video_processor_QueryInterface(IMFTransform *iface, REFIID iid, void **out)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_IMFTransform))
        *out = &impl->IMFTransform_iface;
    else
    {
        *out = NULL;
        WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));
        return E_NOINTERFACE;
    }

    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static ULONG WINAPI video_processor_AddRef(IMFTransform *iface)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);
    ULONG refcount = InterlockedIncrement(&impl->refcount);

    TRACE("iface %p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG WINAPI video_processor_Release(IMFTransform *iface)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);
    ULONG refcount = InterlockedDecrement(&impl->refcount);

    TRACE("iface %p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        video_processor_uninit_allocator(impl);
        if (impl->device_manager)
            IUnknown_Release(impl->device_manager);
        if (impl->wg_transform)
            wg_transform_destroy(impl->wg_transform);
        if (impl->input_type)
            IMFMediaType_Release(impl->input_type);
        if (impl->output_type)
            IMFMediaType_Release(impl->output_type);
        if (impl->attributes)
            IMFAttributes_Release(impl->attributes);
        if (impl->output_attributes)
            IMFAttributes_Release(impl->output_attributes);

        wg_sample_queue_destroy(impl->wg_sample_queue);
        free(impl);
    }

    return refcount;
}

static HRESULT WINAPI video_processor_GetStreamLimits(IMFTransform *iface, DWORD *input_minimum,
        DWORD *input_maximum, DWORD *output_minimum, DWORD *output_maximum)
{
    TRACE("iface %p, input_minimum %p, input_maximum %p, output_minimum %p, output_maximum %p.\n",
            iface, input_minimum, input_maximum, output_minimum, output_maximum);
    *input_minimum = *input_maximum = *output_minimum = *output_maximum = 1;
    return S_OK;
}

static HRESULT WINAPI video_processor_GetStreamCount(IMFTransform *iface, DWORD *inputs, DWORD *outputs)
{
    TRACE("iface %p, inputs %p, outputs %p.\n", iface, inputs, outputs);
    *inputs = *outputs = 1;
    return S_OK;
}

static HRESULT WINAPI video_processor_GetStreamIDs(IMFTransform *iface, DWORD input_size, DWORD *inputs,
        DWORD output_size, DWORD *outputs)
{
    TRACE("iface %p, input_size %lu, inputs %p, output_size %lu, outputs %p.\n", iface,
            input_size, inputs, output_size, outputs);
    return E_NOTIMPL;
}

static HRESULT WINAPI video_processor_GetInputStreamInfo(IMFTransform *iface, DWORD id, MFT_INPUT_STREAM_INFO *info)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);

    TRACE("iface %p, id %#lx, info %p.\n", iface, id, info);

    if (id)
        return MF_E_INVALIDSTREAMNUMBER;

    *info = impl->input_info;
    return S_OK;
}

static HRESULT WINAPI video_processor_GetOutputStreamInfo(IMFTransform *iface, DWORD id, MFT_OUTPUT_STREAM_INFO *info)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);

    TRACE("iface %p, id %#lx, info %p.\n", iface, id, info);

    if (id)
        return MF_E_INVALIDSTREAMNUMBER;

    *info = impl->output_info;
    return S_OK;
}

static HRESULT WINAPI video_processor_GetAttributes(IMFTransform *iface, IMFAttributes **attributes)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);

    TRACE("iface %p, attributes %p\n", iface, attributes);

    if (!attributes)
        return E_POINTER;

    IMFAttributes_AddRef((*attributes = impl->attributes));
    return S_OK;
}

static HRESULT WINAPI video_processor_GetInputStreamAttributes(IMFTransform *iface, DWORD id, IMFAttributes **attributes)
{
    TRACE("iface %p, id %#lx, attributes %p.\n", iface, id, attributes);
    return E_NOTIMPL;
}

static HRESULT WINAPI video_processor_GetOutputStreamAttributes(IMFTransform *iface, DWORD id, IMFAttributes **attributes)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);

    TRACE("iface %p, id %#lx, attributes %p\n", iface, id, attributes);

    if (!attributes)
        return E_POINTER;
    if (id)
        return MF_E_INVALIDSTREAMNUMBER;

    IMFAttributes_AddRef((*attributes = impl->output_attributes));
    return S_OK;
}

static HRESULT WINAPI video_processor_DeleteInputStream(IMFTransform *iface, DWORD id)
{
    TRACE("iface %p, id %#lx.\n", iface, id);
    return E_NOTIMPL;
}

static HRESULT WINAPI video_processor_AddInputStreams(IMFTransform *iface, DWORD streams, DWORD *ids)
{
    TRACE("iface %p, streams %lu, ids %p.\n", iface, streams, ids);
    return E_NOTIMPL;
}

static HRESULT WINAPI video_processor_GetInputAvailableType(IMFTransform *iface, DWORD id, DWORD index,
        IMFMediaType **type)
{
    IMFMediaType *media_type;
    const GUID *subtype;
    HRESULT hr;

    TRACE("iface %p, id %#lx, index %#lx, type %p.\n", iface, id, index, type);

    *type = NULL;

    if (index >= ARRAY_SIZE(input_types))
        return MF_E_NO_MORE_TYPES;
    subtype = input_types[index];

    if (FAILED(hr = MFCreateMediaType(&media_type)))
        return hr;

    if (FAILED(hr = IMFMediaType_SetGUID(media_type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video)))
        goto done;
    if (FAILED(hr = IMFMediaType_SetGUID(media_type, &MF_MT_SUBTYPE, subtype)))
        goto done;

    IMFMediaType_AddRef((*type = media_type));

done:
    IMFMediaType_Release(media_type);
    return hr;
}

static HRESULT WINAPI video_processor_GetOutputAvailableType(IMFTransform *iface, DWORD id, DWORD index,
        IMFMediaType **type)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);
    IMFMediaType *media_type;
    UINT64 frame_size;
    GUID subtype;
    HRESULT hr;

    TRACE("iface %p, id %#lx, index %#lx, type %p.\n", iface, id, index, type);

    *type = NULL;

    if (!impl->input_type)
        return MF_E_NO_MORE_TYPES;

    if (FAILED(hr = IMFMediaType_GetGUID(impl->input_type, &MF_MT_SUBTYPE, &subtype))
            || FAILED(hr = IMFMediaType_GetUINT64(impl->input_type, &MF_MT_FRAME_SIZE, &frame_size)))
        return hr;

    if (index > ARRAY_SIZE(output_types))
        return MF_E_NO_MORE_TYPES;
    if (index > 0)
        subtype = *output_types[index - 1];

    if (FAILED(hr = MFCreateMediaType(&media_type)))
        return hr;

    if (FAILED(hr = IMFMediaType_SetGUID(media_type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video)))
        goto done;
    if (FAILED(hr = IMFMediaType_SetGUID(media_type, &MF_MT_SUBTYPE, &subtype)))
        goto done;
    if (FAILED(hr = IMFMediaType_SetUINT64(media_type, &MF_MT_FRAME_SIZE, frame_size)))
        goto done;

    IMFMediaType_AddRef((*type = media_type));

done:
    IMFMediaType_Release(media_type);
    return hr;
}

static HRESULT WINAPI video_processor_SetInputType(IMFTransform *iface, DWORD id, IMFMediaType *type, DWORD flags)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);
    GUID major, subtype;
    UINT64 frame_size;
    HRESULT hr;
    ULONG i;

    TRACE("iface %p, id %#lx, type %p, flags %#lx.\n", iface, id, type, flags);

    if (!type)
    {
        if (impl->input_type)
        {
            IMFMediaType_Release(impl->input_type);
            impl->input_type = NULL;
        }
        if (impl->wg_transform)
        {
            wg_transform_destroy(impl->wg_transform);
            impl->wg_transform = 0;
        }

        return S_OK;
    }

    if (FAILED(IMFMediaType_GetGUID(type, &MF_MT_MAJOR_TYPE, &major))
            || !IsEqualGUID(&major, &MFMediaType_Video))
        return E_INVALIDARG;
    if (FAILED(IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, &subtype)))
        return MF_E_INVALIDMEDIATYPE;
    if (FAILED(hr = IMFMediaType_GetUINT64(type, &MF_MT_FRAME_SIZE, &frame_size)))
        return hr;

    for (i = 0; i < ARRAY_SIZE(input_types); ++i)
        if (IsEqualGUID(&subtype, input_types[i]))
            break;
    if (i == ARRAY_SIZE(input_types))
        return MF_E_INVALIDMEDIATYPE;
    if (flags & MFT_SET_TYPE_TEST_ONLY)
        return S_OK;

    if (impl->input_type)
        IMFMediaType_Release(impl->input_type);
    IMFMediaType_AddRef((impl->input_type = type));

    if (impl->output_type && FAILED(hr = try_create_wg_transform(impl)))
    {
        IMFMediaType_Release(impl->input_type);
        impl->input_type = NULL;
    }

    if (FAILED(hr) || FAILED(MFCalculateImageSize(&subtype, frame_size >> 32, (UINT32)frame_size,
            (UINT32 *)&impl->input_info.cbSize)))
        impl->input_info.cbSize = 0;

    return hr;
}

static HRESULT WINAPI video_processor_SetOutputType(IMFTransform *iface, DWORD id, IMFMediaType *type, DWORD flags)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);
    GUID major, subtype;
    UINT64 frame_size;
    HRESULT hr;
    ULONG i;

    TRACE("iface %p, id %#lx, type %p, flags %#lx.\n", iface, id, type, flags);

    if (!type)
    {
        if (impl->output_type)
        {
            IMFMediaType_Release(impl->output_type);
            impl->output_type = NULL;
        }
        if (impl->wg_transform)
        {
            wg_transform_destroy(impl->wg_transform);
            impl->wg_transform = 0;
        }

        return S_OK;
    }

    if (FAILED(IMFMediaType_GetGUID(type, &MF_MT_MAJOR_TYPE, &major))
            || !IsEqualGUID(&major, &MFMediaType_Video))
        return E_INVALIDARG;
    if (FAILED(IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, &subtype)))
        return MF_E_INVALIDMEDIATYPE;
    if (FAILED(hr = IMFMediaType_GetUINT64(type, &MF_MT_FRAME_SIZE, &frame_size)))
        return hr;

    for (i = 0; i < ARRAY_SIZE(output_types); ++i)
        if (IsEqualGUID(&subtype, output_types[i]))
            break;
    if (i == ARRAY_SIZE(output_types))
        return MF_E_INVALIDMEDIATYPE;
    if (flags & MFT_SET_TYPE_TEST_ONLY)
        return S_OK;

    if (FAILED(hr = video_processor_uninit_allocator(impl)))
        return hr;

    if (impl->output_type)
        IMFMediaType_Release(impl->output_type);
    IMFMediaType_AddRef((impl->output_type = type));

    if (impl->input_type && FAILED(hr = try_create_wg_transform(impl)))
    {
        IMFMediaType_Release(impl->output_type);
        impl->output_type = NULL;
    }

    if (FAILED(hr) || FAILED(MFCalculateImageSize(&subtype, frame_size >> 32, (UINT32)frame_size,
            (UINT32 *)&impl->output_info.cbSize)))
        impl->output_info.cbSize = 0;

    return hr;
}

static HRESULT WINAPI video_processor_GetInputCurrentType(IMFTransform *iface, DWORD id, IMFMediaType **type)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);
    HRESULT hr;

    TRACE("iface %p, id %#lx, type %p.\n", iface, id, type);

    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    if (!impl->input_type)
        return MF_E_TRANSFORM_TYPE_NOT_SET;

    if (FAILED(hr = MFCreateMediaType(type)))
        return hr;

    if (FAILED(hr = IMFMediaType_CopyAllItems(impl->input_type, (IMFAttributes *)*type)))
        IMFMediaType_Release(*type);

    return hr;
}

static HRESULT WINAPI video_processor_GetOutputCurrentType(IMFTransform *iface, DWORD id, IMFMediaType **type)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);
    HRESULT hr;

    TRACE("iface %p, id %#lx, type %p.\n", iface, id, type);

    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;

    if (!impl->output_type)
        return MF_E_TRANSFORM_TYPE_NOT_SET;

    if (FAILED(hr = MFCreateMediaType(type)))
        return hr;

    if (FAILED(hr = IMFMediaType_CopyAllItems(impl->output_type, (IMFAttributes *)*type)))
        IMFMediaType_Release(*type);

    return hr;
}

static HRESULT WINAPI video_processor_GetInputStatus(IMFTransform *iface, DWORD id, DWORD *flags)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);

    FIXME("iface %p, id %#lx, flags %p stub!\n", iface, id, flags);

    if (!impl->input_type)
        return MF_E_TRANSFORM_TYPE_NOT_SET;

    *flags = MFT_INPUT_STATUS_ACCEPT_DATA;
    return S_OK;
}

static HRESULT WINAPI video_processor_GetOutputStatus(IMFTransform *iface, DWORD *flags)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);

    FIXME("iface %p, flags %p stub!\n", iface, flags);

    if (!impl->output_type)
        return MF_E_TRANSFORM_TYPE_NOT_SET;

    *flags = MFT_OUTPUT_STATUS_SAMPLE_READY;
    return S_OK;
}

static HRESULT WINAPI video_processor_SetOutputBounds(IMFTransform *iface, LONGLONG lower, LONGLONG upper)
{
    TRACE("iface %p, lower %I64d, upper %I64d.\n", iface, lower, upper);
    return E_NOTIMPL;
}

static HRESULT WINAPI video_processor_ProcessEvent(IMFTransform *iface, DWORD id, IMFMediaEvent *event)
{
    FIXME("iface %p, id %#lx, event %p stub!\n", iface, id, event);
    return E_NOTIMPL;
}

static HRESULT WINAPI video_processor_ProcessMessage(IMFTransform *iface, MFT_MESSAGE_TYPE message, ULONG_PTR param)
{
    struct video_processor *processor = impl_from_IMFTransform(iface);
    HRESULT hr;

    TRACE("iface %p, message %#x, param %Ix.\n", iface, message, param);

    switch (message)
    {
    case MFT_MESSAGE_SET_D3D_MANAGER:
        if (FAILED(hr = video_processor_uninit_allocator(processor)))
            return hr;

        if (processor->device_manager)
        {
            processor->output_info.dwFlags &= ~MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
            IUnknown_Release(processor->device_manager);
        }
        if ((processor->device_manager = (IUnknown *)param))
        {
            IUnknown_AddRef(processor->device_manager);
            processor->output_info.dwFlags |= MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
        }
        vpo_reset(&processor->vpo);   /* MYIOSDECK: a new device manager gets the D3D allocator again */
        return S_OK;

    default:
        FIXME("Ignoring message %#x.\n", message);
        return S_OK;
    }
}

static HRESULT WINAPI video_processor_ProcessInput(IMFTransform *iface, DWORD id, IMFSample *sample, DWORD flags)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);

    TRACE("iface %p, id %#lx, sample %p, flags %#lx.\n", iface, id, sample, flags);

    if (!impl->wg_transform)
        return MF_E_TRANSFORM_TYPE_NOT_SET;

    return wg_transform_push_mf(impl->wg_transform, sample, impl->wg_sample_queue);
}

static HRESULT WINAPI video_processor_ProcessOutput(IMFTransform *iface, DWORD flags, DWORD count,
        MFT_OUTPUT_DATA_BUFFER *samples, DWORD *status)
{
    struct video_processor *impl = impl_from_IMFTransform(iface);
    IMFSample *output_sample;
    HRESULT hr;
    BOOL playback_mode, provide_samples;

    TRACE("iface %p, flags %#lx, count %lu, samples %p, status %p.\n", iface, flags, count, samples, status);

    if (count != 1)
        return E_INVALIDARG;

    if (!impl->wg_transform)
        return MF_E_TRANSFORM_TYPE_NOT_SET;

    samples->dwStatus = 0;

    if (FAILED(IMFAttributes_GetUINT32(impl->attributes, &MF_XVP_PLAYBACK_MODE, (UINT32 *) &playback_mode)))
        playback_mode = FALSE;

    provide_samples = (impl->output_info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) && !playback_mode;

    if (provide_samples)
    {
        /* MYIOSDECK: the D3D allocator, or system memory once it failed (logged once each) */
        struct vpo_info info;

        video_processor_vpo_info(impl, &info);
        if (FAILED(hr = vpo_output_sample(&impl->vpo, &video_processor_vpo_ops, impl, &info, (void **)&output_sample)))
        {
            vpo_output_result(&impl->vpo, &video_processor_vpo_ops, impl, "video processor", hr);
            return hr;
        }
    }
    else
    {
        if (!(output_sample = samples->pSample))
            return E_INVALIDARG;
        IMFSample_AddRef(output_sample);
    }

    vp_set_inside(TRUE);   /* MYIOSDECK: the processor's own reads aren't the program's */
    hr = wg_transform_read_mf(impl->wg_transform, output_sample, impl->output_info.cbSize, &samples->dwStatus, NULL);
    vp_set_inside(FALSE);
    if (FAILED(hr))
    {
        vpo_output_result(&impl->vpo, &video_processor_vpo_ops, impl, "video processor", hr);
        goto done;
    }
    wg_sample_queue_flush(impl->wg_sample_queue, false);

    if (provide_samples)
    {
        /* MYIOSDECK, round 6 item 8: see how the program reads it */
        if (!impl->read_log)
            impl->read_log = calloc(1, sizeof(*impl->read_log));
        if (impl->read_log)
            vp_patch(output_sample, VP_HOOK_SAMPLE, impl->read_log, !impl->vpo.fallback);
        samples->pSample = output_sample;
        IMFSample_AddRef(output_sample);
    }

done:
    IMFSample_Release(output_sample);
    return hr;
}

static const IMFTransformVtbl video_processor_vtbl =
{
    video_processor_QueryInterface,
    video_processor_AddRef,
    video_processor_Release,
    video_processor_GetStreamLimits,
    video_processor_GetStreamCount,
    video_processor_GetStreamIDs,
    video_processor_GetInputStreamInfo,
    video_processor_GetOutputStreamInfo,
    video_processor_GetAttributes,
    video_processor_GetInputStreamAttributes,
    video_processor_GetOutputStreamAttributes,
    video_processor_DeleteInputStream,
    video_processor_AddInputStreams,
    video_processor_GetInputAvailableType,
    video_processor_GetOutputAvailableType,
    video_processor_SetInputType,
    video_processor_SetOutputType,
    video_processor_GetInputCurrentType,
    video_processor_GetOutputCurrentType,
    video_processor_GetInputStatus,
    video_processor_GetOutputStatus,
    video_processor_SetOutputBounds,
    video_processor_ProcessEvent,
    video_processor_ProcessMessage,
    video_processor_ProcessInput,
    video_processor_ProcessOutput,
};

HRESULT video_processor_create(REFIID riid, void **ret)
{
    const MFVIDEOFORMAT input_format =
    {
        .dwSize = sizeof(MFVIDEOFORMAT),
        .videoInfo = {.dwWidth = 1920, .dwHeight = 1080},
        .guidFormat = MFVideoFormat_I420,
    };
    const MFVIDEOFORMAT output_format =
    {
        .dwSize = sizeof(MFVIDEOFORMAT),
        .videoInfo = {.dwWidth = 1920, .dwHeight = 1080},
        .guidFormat = MFVideoFormat_NV12,
    };
    struct video_processor *impl;
    HRESULT hr;

    TRACE("riid %s, ret %p.\n", debugstr_guid(riid), ret);

    if (FAILED(hr = check_video_transform_support(&input_format, &output_format)))
    {
        ERR_(winediag)("GStreamer doesn't support video conversion, please install appropriate plugins.\n");
        return hr;
    }

    if (!(impl = calloc(1, sizeof(*impl))))
        return E_OUTOFMEMORY;

    if (FAILED(hr = MFCreateAttributes(&impl->attributes, 0)))
        goto failed;
    if (FAILED(hr = IMFAttributes_SetUINT32(impl->attributes, &MF_SA_D3D11_AWARE, TRUE)))
        goto failed;
    /* native only has MF_SA_D3D_AWARE on Win7, but it is useful to have in mfreadwrite */
    if (FAILED(hr = IMFAttributes_SetUINT32(impl->attributes, &MF_SA_D3D_AWARE, TRUE)))
        goto failed;
    if (FAILED(hr = MFCreateAttributes(&impl->output_attributes, 0)))
        goto failed;
    if (FAILED(hr = wg_sample_queue_create(&impl->wg_sample_queue)))
        goto failed;

    impl->IMFTransform_iface.lpVtbl = &video_processor_vtbl;
    impl->refcount = 1;

    *ret = &impl->IMFTransform_iface;
    TRACE("Created %p\n", *ret);
    return S_OK;

failed:
    if (impl->output_attributes)
        IMFAttributes_Release(impl->output_attributes);
    if (impl->attributes)
        IMFAttributes_Release(impl->attributes);
    free(impl);
    return hr;
}
