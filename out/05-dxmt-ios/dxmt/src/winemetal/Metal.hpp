#pragma once
// Changed for MYIOSDECK (spec 07 A2): contains an LGPL-2.1-or-later block from dxmt-d3d9
// v0.4-d3d9 (e8dd4c6), marked inline (see LICENSE-NOTES.md). Changed for spec 05
// clarification 10: LGPL-2.1-or-later blocks from steamac's DXMT patches 0008 and 0011,
// marked inline, and the residency-set wrappers 0023 needs (MYIOSDECK's own). Spec 05
// clarification 20: the compute pipeline info's new field. The build 109 regression: Reference
// is returned in a register on ARM64EC. Upstream: DXMT a3a6e8f, MIT.

#include "./winemetal.h"
#include <cstddef>
#include <string>
#include <cstring>
#include <vector>

namespace WMT {

class String;

class Object {
public:
  obj_handle_t handle;

  Object() {
    handle = NULL_OBJECT_HANDLE;
  }

  Object(obj_handle_t h) {
    handle = h;
  }

  void
  retain() {
    NSObject_retain(handle);
  }

  void
  release() {
    NSObject_release(handle);
  }

  String description();

  bool
  operator==(std::nullptr_t) const {
    return handle == 0;
  }
  bool
  operator!=(std::nullptr_t) const {
    return handle != 0;
  }
  bool
  operator==(Object obj) const {
    return handle == obj.handle;
  }
  bool
  operator!=(Object obj) const {
    return handle != obj.handle;
  }

  operator bool() const {
    return handle != 0;
  }

  operator obj_handle_t() const {
    return handle;
  }
};

/* MYIOSDECK spec 05, the build 109 regression: on ARM64EC a Reference is returned in a
   register, so no function returning one by value gets an entry or exit thunk that shifts its
   arguments under a name plain functions share (util/com/com_pointer.hpp says why). */
#ifndef DXMT_ARM64EC_TRIVIAL_ABI
#if defined(__clang__) && (defined(__arm64ec__) || defined(_M_ARM64EC))
#define DXMT_ARM64EC_TRIVIAL_ABI [[clang::trivial_abi]]
#else
#define DXMT_ARM64EC_TRIVIAL_ABI
#endif
#endif

template <typename Class> class DXMT_ARM64EC_TRIVIAL_ABI Reference : public Class {
public:
  Reference() {
    this->handle = NULL_OBJECT_HANDLE;
  }
  Reference(const Reference &copy) : Class() { /* base named: clean under GCC -Wextra (spec 05 clarification 10's host test) */
    this->handle = copy.handle;
    this->retain();
  }
  Reference(Reference &&move) noexcept {
    this->handle = move.handle;
    move.handle = NULL_OBJECT_HANDLE;
  }
  Reference(Class non_retained) {
    this->handle = non_retained.handle;
    this->retain();
  }
  Reference(obj_handle_t retained) {
    this->handle = retained;
  }

  /* LGPL-2.1-or-later, from steamac's DXMT patch 0011 (SteveTanSaMa): the assignments
     keep ownership right when the source aliases this reference's own object (self
     assignment, or the last owning reference passed in borrowed). */
  Reference &
  operator=(const Reference &copy) {
    return operator=(static_cast<Class>(copy));
  }
  Reference &
  operator=(Class non_retained) {
    // The borrowed input may alias our last owning reference.
    non_retained.retain();
    if (this->handle != NULL_OBJECT_HANDLE)
      this->release();
    this->handle = non_retained.handle;
    return *this;
  }
  Reference &
  operator=(Reference &&move) noexcept {
    if (this == &move)
      return *this;
    if (this->handle != NULL_OBJECT_HANDLE)
      this->release();
    this->handle = move.handle;
    move.handle = NULL_OBJECT_HANDLE;
    return *this;
  }
  /* end of LGPL block */
  Reference &
  operator=(std::nullptr_t) {
    if (this->handle != NULL_OBJECT_HANDLE)
      this->release();
    this->handle = NULL_OBJECT_HANDLE;
    return *this;
  }

  ~Reference() {
    if (this->handle == NULL_OBJECT_HANDLE)
      return;
    this->release();
    this->handle = NULL_OBJECT_HANDLE;
  }
};

template <typename Class> class Array : public Object {
public:
  uint64_t
  count() const {
    return NSArray_count(handle);
  }

  Class
  object(uint64_t index) const {
    return Class{NSArray_object(handle, index)};
  }
};

class String : public Object {
public:
  static String
  string(const char *data, WMTStringEncoding encoding) {
    return String{NSString_string(data, encoding)};
  }

  bool
  getCString(char *buffer, uint64_t maxLength, WMTStringEncoding encoding) {
    return NSString_getCString(handle, buffer, maxLength, encoding);
  }

  uint64_t
  lengthOfBytesUsingEncoding(WMTStringEncoding encoding) {
    return NSString_lengthOfBytesUsingEncoding(handle, encoding);
  }

  std::string
  getUTF8String() {
    auto len = lengthOfBytesUsingEncoding(WMTUTF8StringEncoding);
    std::vector<char> str(len + 1);
    getCString(str.data(), len + 1, WMTUTF8StringEncoding);
    return std::string(str.data());
  }
};

inline String
Object::description() {
  return String{NSObject_description(handle)};
}

class Error : public Object {
public:
  /* LGPL-2.1-or-later, from steamac's DXMT patch 0008 (osy): out-error slot for the
     creation wrappers. The unix side retains the error before writing the handle back,
     so drop whatever a previous call left here first; a retry reusing one
     Reference<Error> would otherwise leak it. */
  obj_handle_t *
  out_handle() {
    if (handle) {
      NSObject_release(handle);
      handle = 0;
    }
    return &handle;
  }
};

class DispatchData : public Object {
public:
};

class Event : public Object {
public:
};

class SharedEvent : public Event {
public:
  uint64_t
  signaledValue() {
    return MTLSharedEvent_signaledValue(handle);
  }

  void
  signalValue(uint64_t value) {
    MTLSharedEvent_signalValue(handle, value);
  }

  mach_port_t
  createMachPort() {
    return MTLSharedEvent_createMachPort(handle);
  }

  bool
  waitUntilSignaledValue(uint64_t value, uint64_t timeout) {
    return MTLSharedEvent_waitUntilSignaledValue(handle, value, timeout);
  }
};

class Fence : public Object {
public:
};

class Resource : public Object {
public:
};

class Texture : public Resource {
public:
  Reference<Texture>
  newTextureView(
      WMTPixelFormat format, WMTTextureType texture_type, uint16_t level_start, uint16_t level_count,
      uint16_t slice_start, uint16_t slice_count, struct WMTTextureSwizzleChannels swizzle,
      uint64_t &out_gpu_resource_id
  ) {
    return Reference<Texture>(MTLTexture_newTextureView(
        handle, format, texture_type, level_start, level_count, slice_start, slice_count, swizzle, &out_gpu_resource_id
    ));
  }

  WMTPixelFormat
  pixelFormat() {
    return MTLTexture_pixelFormat(handle);
  }

  uint64_t
  width() {
    return MTLTexture_width(handle);
  }

  uint64_t
  height() {
    return MTLTexture_height(handle);
  }

  uint64_t
  depth() {
    return MTLTexture_depth(handle);
  }

  uint64_t
  arrayLength() {
    return MTLTexture_arrayLength(handle);
  }

  uint64_t
  mipmapLevelCount() {
    return MTLTexture_mipmapLevelCount(handle);
  }

  void
  replaceRegion(
      WMTOrigin origin, WMTSize size, uint64_t level, uint64_t slice, const void *pixelBytes, uint64_t bytesPerRow,
      uint64_t bytesPerImage
  ) {
    WMTMemoryPointer data;
    data.set((void *)pixelBytes);
    return MTLTexture_replaceRegion(handle, origin, size, level, slice, data, bytesPerRow, bytesPerImage);
  }
};

class Buffer : public Resource {
public:
  Reference<Texture>
  newTexture(WMTTextureInfo &info, uint64_t offset, uint64_t bytes_per_row) {
    return Reference<Texture>(MTLBuffer_newTexture(handle, &info, offset, bytes_per_row));
  }

  void
  didModifyRange(uint64_t start, uint64_t length) {
    MTLBuffer_didModifyRange(handle, start, length);
  }

  void
  updateContents(uint64_t offset, const void *data, uint64_t length) {
    WMTConstMemoryPointer ptr;
    ptr.set(data);
    MTLBuffer_updateContents(handle, offset, ptr, length);
  }
};

class SamplerState : public Object {
public:
};

class DepthStencilState : public Object {
public:
};

class CommandEncoder : public Object {
public:
  void
  endEncoding() {
    MTLCommandEncoder_endEncoding(handle);
  }

  void
  setLabel(String label) {
    MTLCommandEncoder_setLabel(handle, label);
  }
};

class ComputePipelineState : public Object {
public:
};

class RenderPipelineState : public Object {
public:
};

class RenderCommandEncoder : public CommandEncoder {
public:
  void
  encodeCommands(const wmtcmd_render_nop *cmd_head) {
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)cmd_head);
  }

  void
  setVertexBuffer(Buffer buffer, uint64_t offset, uint8_t index) {
    struct wmtcmd_render_setbuffer cmd;
    cmd.type = WMTRenderCommandSetVertexBuffer;
    cmd.next.set(nullptr);
    cmd.buffer = buffer;
    cmd.offset = offset;
    cmd.index = index;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }

  void
  setFragmentBuffer(Buffer buffer, uint64_t offset, uint8_t index) {
    struct wmtcmd_render_setbuffer cmd;
    cmd.type = WMTRenderCommandSetFragmentBuffer;
    cmd.next.set(nullptr);
    cmd.buffer = buffer;
    cmd.offset = offset;
    cmd.index = index;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }

  void
  setMeshBuffer(Buffer buffer, uint64_t offset, uint8_t index) {
    struct wmtcmd_render_setbuffer cmd;
    cmd.type = WMTRenderCommandSetMeshBuffer;
    cmd.next.set(nullptr);
    cmd.buffer = buffer;
    cmd.offset = offset;
    cmd.index = index;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }

  void
  setObjectBuffer(Buffer buffer, uint64_t offset, uint8_t index) {
    struct wmtcmd_render_setbuffer cmd;
    cmd.type = WMTRenderCommandSetObjectBuffer;
    cmd.next.set(nullptr);
    cmd.buffer = buffer;
    cmd.offset = offset;
    cmd.index = index;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }

  void
  memoryBarrier(WMTBarrierScope scope, WMTRenderStages stages_after, WMTRenderStages stages_before) {
    struct wmtcmd_render_memory_barrier cmd;
    cmd.type = WMTRenderCommandMemoryBarrier;
    cmd.next.set(nullptr);
    cmd.scope = scope;
    cmd.stages_before = stages_before;
    cmd.stages_after = stages_after;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }

  void
  useResource(Resource resource, WMTResourceUsage usage, WMTRenderStages stages) {
    struct wmtcmd_render_useresource cmd;
    cmd.type = WMTRenderCommandUseResource;
    cmd.next.set(nullptr);
    cmd.resource = resource;
    cmd.usage = usage;
    cmd.stages = stages;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  };

  void
  setRenderPipelineState(RenderPipelineState pso) {
    struct wmtcmd_render_setpso cmd;
    cmd.type = WMTRenderCommandSetPSO;
    cmd.next.set(nullptr);
    cmd.pso = pso;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }

  /* spec 07: LGPL-2.1-or-later, from dxmt-d3d9 v0.4-d3d9 (e8dd4c6) Metal.hpp */
  void
  setDepthStencilState(DepthStencilState dsso, uint8_t stencil_ref = 0) {
    struct wmtcmd_render_setdsso cmd;
    cmd.type = WMTRenderCommandSetDSSO;
    cmd.next.set(nullptr);
    cmd.dsso = dsso;
    cmd.stencil_ref = stencil_ref;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }

  void
  setFragmentSamplerState(SamplerState sampler, uint8_t index) {
    struct wmtcmd_render_setsamplerstate cmd;
    cmd.type = WMTRenderCommandSetFragmentSamplerState;
    cmd.next.set(nullptr);
    cmd.sampler = sampler;
    cmd.index = index;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }
  /* end of LGPL block */

  void
  drawPrimitives(WMTPrimitiveType primitive_type, uint32_t vertex_start, uint32_t vertex_count) {
    struct wmtcmd_render_draw cmd;
    cmd.type = WMTRenderCommandDraw;
    cmd.next.set(nullptr);
    cmd.primitive_type = primitive_type;
    cmd.vertex_start = vertex_start;
    cmd.vertex_count = vertex_count;
    cmd.base_instance = 0;
    cmd.instance_count = 1;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }

  void
  setFragmentTexture(Texture texture, uint8_t index) {
    struct wmtcmd_render_settexture cmd;
    cmd.type = WMTRenderCommandSetFragmentTexture;
    cmd.next.set(nullptr);
    cmd.texture = texture;
    cmd.index = index;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  };

  void
  setFragmentBytes(const void *buf, uint64_t length, uint8_t index) {
    struct wmtcmd_render_setbytes cmd;
    cmd.type = WMTRenderCommandSetFragmentBytes;
    cmd.next.set(nullptr);
    cmd.bytes.set((void *)buf);
    cmd.length = length;
    cmd.index = index;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }

  void
  setViewport(WMTViewport viewport) {
    struct wmtcmd_render_setviewports cmd;
    cmd.type = WMTRenderCommandSetViewports;
    cmd.next.set(nullptr);
    cmd.viewports.set(&viewport);
    cmd.viewport_count = 1;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  };

  void
  waitForFence(Fence fence, WMTRenderStages before) {
    struct wmtcmd_render_fence_op cmd;
    cmd.type = WMTRenderCommandWaitForFence;
    cmd.next.set(nullptr);
    cmd.fence = fence.handle;
    cmd.stages = before;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }

  void
  updateFence(Fence fence, WMTRenderStages after) {
    struct wmtcmd_render_fence_op cmd;
    cmd.type = WMTRenderCommandUpdateFence;
    cmd.next.set(nullptr);
    cmd.fence = fence.handle;
    cmd.stages = after;
    MTLRenderCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }
};

class BlitCommandEncoder : public CommandEncoder {
public:
  void
  encodeCommands(const wmtcmd_blit_nop *cmd_head) {
    MTLBlitCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)cmd_head);
  }

  void
  waitForFence(Fence fence) {
    struct wmtcmd_blit_fence_op cmd;
    cmd.type = WMTBlitCommandWaitForFence;
    cmd.next.set(nullptr);
    cmd.fence = fence.handle;
    MTLBlitCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }

  void
  updateFence(Fence fence) {
    struct wmtcmd_blit_fence_op cmd;
    cmd.type = WMTBlitCommandUpdateFence;
    cmd.next.set(nullptr);
    cmd.fence = fence.handle;
    MTLBlitCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }
};

class ComputeCommandEncoder : public CommandEncoder {
public:
  void
  encodeCommands(const wmtcmd_compute_nop *cmd_head) {
    MTLComputeCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)cmd_head);
  }

  void
  waitForFence(Fence fence) {
    struct wmtcmd_compute_fence_op cmd;
    cmd.type = WMTComputeCommandWaitForFence;
    cmd.next.set(nullptr);
    cmd.fence = fence.handle;
    MTLComputeCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }

  void
  updateFence(Fence fence) {
    struct wmtcmd_compute_fence_op cmd;
    cmd.type = WMTComputeCommandUpdateFence;
    cmd.next.set(nullptr);
    cmd.fence = fence.handle;
    MTLComputeCommandEncoder_encodeCommands(handle, (const wmtcmd_base *)&cmd);
  }
};

class MetalDrawable : public Object {
public:
  Texture
  texture() {
    return Texture{MetalDrawable_texture(handle)};
  };
};

class MetalLayer : public Object {
public:
  MetalDrawable
  nextDrawable() {
    return MetalDrawable{MetalLayer_nextDrawable(handle)};
  };

  void
  setProps(const WMTLayerProps &props) {
    MetalLayer_setProps(handle, &props);
  };

  void
  getProps(WMTLayerProps &props) {
    MetalLayer_getProps(handle, &props);
  };

  bool
  setColorSpace(WMTColorSpace colorspace) {
    return MetalLayer_setColorSpace(handle, colorspace);
  };
};

class FXTemporalScaler : public Object {
public:
};

class FXSpatialScaler : public Object {
public:
};

class LogContainer : public Object {
public:
  std::vector<Object>
  elements() {
    std::vector<Object> ret;
    uint64_t read = 0;
    uint64_t start;
    do {
      start = ret.size();
      ret.resize(start + 4);
      read = MTLLogContainer_enumerate(handle, start, 4, (obj_handle_t *)ret.data() + start);
    } while (read == 4);
    ret.resize(start + read);
    return ret;
  };
};

class CommandBuffer : public Object {
public:
  void
  commit() {
    return MTLCommandBuffer_commit(handle);
  }

  void
  waitUntilCompleted() {
    return MTLCommandBuffer_waitUntilCompleted(handle);
  }

  WMTCommandBufferStatus
  status() {
    return MTLCommandBuffer_status(handle);
  }

  Error
  error() {
    return Error{MTLCommandBuffer_error(handle)};
  }

  LogContainer
  logs() {
    return LogContainer{MTLCommandBuffer_logs(handle)};
  }

  void
  encodeSignalEvent(Event event, uint64_t value) {
    return MTLCommandBuffer_encodeSignalEvent(handle, event.handle, value);
  }

  void
  encodeWaitForEvent(Event event, uint64_t value) {
    return MTLCommandBuffer_encodeWaitForEvent(handle, event.handle, value);
  }

  RenderCommandEncoder
  renderCommandEncoder(WMTRenderPassInfo &info) {
    return RenderCommandEncoder{MTLCommandBuffer_renderCommandEncoder(handle, &info)};
  }

  BlitCommandEncoder
  blitCommandEncoder() {
    return BlitCommandEncoder{MTLCommandBuffer_blitCommandEncoder(handle)};
  }

  ComputeCommandEncoder
  computeCommandEncoder(bool concurrent) {
    return ComputeCommandEncoder{MTLCommandBuffer_computeCommandEncoder(handle, concurrent)};
  }

  void
  presentDrawable(MetalDrawable drawable) {
    MTLCommandBuffer_presentDrawable(handle, drawable);
  }

  void
  presentDrawableAfterMinimumDuration(MetalDrawable drawable, double after) {
    MTLCommandBuffer_presentDrawableAfterMinimumDuration(handle, drawable, after);
  }

  void
  encodeSpatialScale(FXSpatialScaler scaler, Texture color, Texture output, Fence fence) {
    MTLCommandBuffer_encodeSpatialScale(handle, scaler, color, output, fence);
  }

  void
  encodeTemporalScale(
      FXTemporalScaler scaler, Texture color, Texture output, Texture depth, Texture motion, Texture exposure,
      Fence fence, const WMTFXTemporalScalerProps &props
  ) {
    MTLCommandBuffer_encodeTemporalScale(handle, scaler, color, output, depth, motion, exposure, fence, &props);
  }
};

/* MYIOSDECK spec 05 clarification 10: an MTLResidencySet (iOS 18 and later), for steamac's
   DXMT patch 0023. Allocations are MTLBuffer / MTLTexture handles. */
class ResidencySet : public Object {
public:
  void
  addAllocations(const obj_handle_t *allocations, uint64_t count) {
    MTLResidencySet_addAllocations(handle, allocations, count);
  }

  void
  removeAllocations(const obj_handle_t *allocations, uint64_t count) {
    MTLResidencySet_removeAllocations(handle, allocations, count);
  }

  void
  commit() {
    MTLResidencySet_commit(handle);
  }
};

class CommandQueue : public Object {
public:
  CommandBuffer
  commandBuffer() {
    return CommandBuffer{MTLCommandQueue_commandBuffer(handle)};
  }

  /* spec 05 clarification 10: the set's allocations are resident for every command
     buffer of this queue */
  void
  addResidencySet(ResidencySet residency_set) {
    MTLCommandQueue_addResidencySet(handle, residency_set.handle);
  }
};

class Function : public Object {};

class Library : public Object {
public:
  Reference<Function>
  newFunction(const char *name) {
    return Reference<Function>(MTLLibrary_newFunction(handle, name));
  }

  Reference<Function>
  newFunctionWithConstants(
      const char *name, const WMTFunctionConstant *constants, uint32_t num_constants, Error &error
  ) {
    return Reference<Function>(
        MTLLibrary_newFunctionWithConstants(handle, name, constants, num_constants, error.out_handle())
    );
  }
};

class BinaryArchive : public Object {
public:
  void
  serialize(const char *url, Error &error) {
    MTLBinaryArchive_serialize(handle, url, error.out_handle());
  }
};

/* defined below; Device's wrappers start every info from it (spec 05 clarification 23) */
inline void InitializeComputePipelineInfo(WMTComputePipelineInfo &info);

class Device : public Object {
public:
  uint64_t
  recommendedMaxWorkingSetSize() const {
    return MTLDevice_recommendedMaxWorkingSetSize(handle);
  }

  uint64_t
  currentAllocatedSize() const {
    return MTLDevice_currentAllocatedSize(handle);
  }

  String
  name() const {
    return String{MTLDevice_name(handle)};
  }

  uint64_t
  registryID() const {
    return MTLDevice_registryID(handle);
  }

  Reference<CommandQueue>
  newCommandQueue(uint64_t maxCommandBufferCount) {
    return Reference<CommandQueue>(MTLDevice_newCommandQueue(handle, maxCommandBufferCount));
  }

  Reference<SharedEvent>
  newSharedEvent() {
    return Reference<SharedEvent>(MTLDevice_newSharedEvent(handle));
  }

  Reference<SharedEvent>
  newSharedEventWithMachPort(mach_port_t mach_port) {
    return Reference<SharedEvent>(MTLDevice_newSharedEventWithMachPort(handle, mach_port));
  }

  Reference<Buffer>
  newBuffer(WMTBufferInfo &info) {
    return Reference<Buffer>(MTLDevice_newBuffer(handle, &info));
  }

  Reference<SamplerState>
  newSamplerState(WMTSamplerInfo &info) {
    return Reference<SamplerState>(MTLDevice_newSamplerState(handle, &info));
  }

  Reference<DepthStencilState>
  newDepthStencilState(const WMTDepthStencilInfo &info) {
    return Reference<DepthStencilState>(MTLDevice_newDepthStencilState(handle, &info));
  }

  Reference<Texture>
  newTexture(WMTTextureInfo &info) {
    return Reference<Texture>(MTLDevice_newTexture(handle, &info));
  }

  Reference<Library>
  newLibrary(const void *bytecode, uint64_t bytecode_length, Error &error) {
    auto data = DispatchData_alloc_init((uint64_t)bytecode, bytecode_length);
    auto ret = Reference<Library>(MTLDevice_newLibrary(handle, data, error.out_handle()));
    NSObject_release(data);
    return ret;
  }

  Reference<Library>
  newLibraryFromNativeBuffer(uint64_t bytecode, uint64_t bytecode_length, Error &error) {
    auto data = DispatchData_alloc_init(bytecode, bytecode_length);
    auto ret = Reference<Library>(MTLDevice_newLibrary(handle, data, error.out_handle()));
    NSObject_release(data);
    return ret;
  }

  Reference<Library>
  newLibrary(DispatchData data, Error &error) {
    return Reference<Library>(MTLDevice_newLibrary(handle, data, error.out_handle()));
  }

  Reference<ComputePipelineState>
  newComputePipelineState(const Function &compute_function, Error &error) {
    // spec 05 clarification 23: from the initializer, so every field (item 20's included) is set
    WMTComputePipelineInfo info;
    InitializeComputePipelineInfo(info);
    info.compute_function = compute_function;
    return Reference<ComputePipelineState>(MTLDevice_newComputePipelineState(handle, &info, error.out_handle()));
  }

  Reference<ComputePipelineState>
  newComputePipelineState(const Function &compute_function, bool tgsize_is_multiple_of_sgwidth, Error &error) {
    // spec 05 clarification 23: from the initializer, so every field (item 20's included) is set
    WMTComputePipelineInfo info;
    InitializeComputePipelineInfo(info);
    info.compute_function = compute_function;
    info.tgsize_is_multiple_of_sgwidth = tgsize_is_multiple_of_sgwidth;
    return Reference<ComputePipelineState>(MTLDevice_newComputePipelineState(handle, &info, error.out_handle()));
  }

  Reference<RenderPipelineState>
  newRenderPipelineState(const WMTRenderPipelineInfo &info, Error &error) {
    return Reference<RenderPipelineState>(MTLDevice_newRenderPipelineState(handle, &info, error.out_handle()));
  }

  Reference<ComputePipelineState>
  newComputePipelineState(const WMTComputePipelineInfo &info, Error &error) {
    return Reference<ComputePipelineState>(MTLDevice_newComputePipelineState(handle, &info, error.out_handle()));
  }

  Reference<RenderPipelineState>
  newRenderPipelineState(const WMTMeshRenderPipelineInfo &info, Error &error) {
    return Reference<RenderPipelineState>(MTLDevice_newMeshRenderPipelineState(handle, &info, error.out_handle()));
  }

  Reference<Fence>
  newFence() {
    return Reference<Fence>(MTLDevice_newFence(handle));
  }

  Reference<Event>
  newEvent() {
    return Reference<Event>(MTLDevice_newEvent(handle));
  }

  uint64_t
  minimumLinearTextureAlignmentForPixelFormat(WMTPixelFormat format) {
    return MTLDevice_minimumLinearTextureAlignmentForPixelFormat(handle, format);
  }

  bool
  supportsFamily(WMTGPUFamily gpu_family) {
    return MTLDevice_supportsFamily(handle, gpu_family);
  }

  bool
  supportsBCTextureCompression() {
    return MTLDevice_supportsBCTextureCompression(handle);
  }

  bool
  supportsTextureSampleCount(uint8_t sample_count) {
    return MTLDevice_supportsTextureSampleCount(handle, sample_count);
  }

  bool
  hasUnifiedMemory() {
    return MTLDevice_hasUnifiedMemory(handle);
  }

  Reference<FXTemporalScaler>
  newTemporalScaler(const WMTFXTemporalScalerInfo &info) {
    return Reference<FXTemporalScaler>(MTLDevice_newTemporalScaler(handle, &info));
  }

  Reference<FXSpatialScaler>
  newSpatialScaler(const WMTFXSpatialScalerInfo &info) {
    return Reference<FXSpatialScaler>(MTLDevice_newSpatialScaler(handle, &info));
  }

  Reference<BinaryArchive>
  newBinaryArchive(const char *url, Error &error) {
    return Reference<BinaryArchive>(MTLDevice_newBinaryArchive(handle, url, error.out_handle()));
  }

  /* spec 05 clarification 10: null below iOS 18 (and for 32-bit callers) */
  Reference<ResidencySet>
  newResidencySet(uint64_t initial_capacity, Error &error) {
    return Reference<ResidencySet>(MTLDevice_newResidencySet(handle, initial_capacity, error.out_handle()));
  }

  bool
  supportsFXSpatialScaler() {
    return MTLDevice_supportsFXSpatialScaler(handle);
  }

  bool
  supportsFXTemporalScaler() {
    return MTLDevice_supportsFXTemporalScaler(handle);
  }

  void
  setShouldMaximizeConcurrentCompilation(bool value) {
    MTLDevice_setShouldMaximizeConcurrentCompilation(handle, value);
  }

  Reference<Texture>
  newSharedTexture(WMTTextureInfo &info) {
    return Reference<Texture>(MTLDevice_newSharedTexture(handle, &info));
  }
};

inline Reference<Array<Device>>
CopyAllDevices() {
  return Reference<Array<Device>>(WMTCopyAllDevices());
}

class CaptureManager : public Object {
public:
  static CaptureManager
  sharedCaptureManager() {
    return CaptureManager{MTLCaptureManager_sharedCaptureManager()};
  };

  bool
  startCapture(WMTCaptureInfo &info) {
    return MTLCaptureManager_startCapture(handle, &info);
  };

  void
  stopCapture() {
    MTLCaptureManager_stopCapture(handle);
  };
};

class DeveloperHUDProperties : public Object {
public:
  static DeveloperHUDProperties
  instance() {
    return DeveloperHUDProperties{DeveloperHUDProperties_instance()};
  };

  bool
  addLabel(String label, String after) {
    return DeveloperHUDProperties_addLabel(handle, label, after);
  }

  void
  updateLabel(String label, String value) {
    DeveloperHUDProperties_updateLabel(handle, label, value);
  }

  void
  remove(String label) {
    DeveloperHUDProperties_remove(handle, label);
  }
};

class CacheReader : public Object {
public:
  static Reference<CacheReader>
  alloc_init(const char *path, uint64_t version) {
    return Reference<CacheReader>(CacheReader_alloc_init(path, version));
  };

  Reference<DispatchData>
  get(const void *key, uint64_t length) {
    return Reference<DispatchData>(CacheReader_get(handle, key, length));
  };

  template <typename K>
  Reference<DispatchData>
  get(const K &key) {
    return Reference<DispatchData>(CacheReader_get(handle, reinterpret_cast<const void *>(&key), sizeof(key)));
  };
};

class CacheWriter : public Object {
public:
  static Reference<CacheWriter>
  alloc_init(const char *path, uint64_t version) {
    return Reference<CacheWriter>(CacheWriter_alloc_init(path, version));
  };

  void
  set(const void *key, uint64_t key_length, DispatchData value) {
    CacheWriter_set(handle, key, key_length, value);
  };

  template <typename K>
  void
  set(const K &key, DispatchData value) {
    set(reinterpret_cast<const void *>(&key), sizeof(key), value);
  };
};

inline Reference<Object>
MakeAutoreleasePool() {
  return Reference<Object>(NSAutoreleasePool_alloc_init());
}

inline Reference<String>
MakeString(const char *data, WMTStringEncoding encoding) {
  return Reference<String>(NSString_alloc_init(data, encoding));
}

inline Reference<DispatchData>
MakeDispatchData(uint64_t native_ptr, uint64_t length) {
  return Reference<DispatchData>(DispatchData_alloc_init(native_ptr, length));
}

inline Reference<DispatchData>
MakeDispatchData(void *native_ptr, uint64_t length) {
  return Reference<DispatchData>(DispatchData_alloc_init((uint64_t)native_ptr, length));
}

inline Object
CreateMetalViewFromHWND(intptr_t hwnd, Device device, MetalLayer &layer) {
  return {::CreateMetalViewFromHWND(hwnd, device.handle, &layer.handle)};
}

inline void
ReleaseMetalView(Object view) {
  return ::ReleaseMetalView(view.handle);
}

inline void
InitializeRenderPassInfo(WMTRenderPassInfo &info) {
  std::memset(&info, 0, sizeof(WMTRenderPassInfo));
  for (unsigned i = 0; i < 8; i++) {
    info.colors[i].store_action = WMTStoreActionStore;
    info.colors[i].clear_color.a = 1.0f;
  }
  info.stencil.load_action = WMTLoadActionClear;
  info.depth.load_action = WMTLoadActionClear;
  info.depth.clear_depth = 1.0f;
};

inline void
InitializeRenderPipelineInfo(WMTRenderPipelineInfo &info) {
  for (unsigned i = 0; i < 8; i++) {
    info.colors[i].pixel_format = WMTPixelFormatInvalid;
    info.colors[i].write_mask = WMTColorWriteMaskAll;
    info.colors[i].blending_enabled = false;
    info.colors[i].alpha_blend_operation = WMTBlendOperationAdd;
    info.colors[i].rgb_blend_operation = WMTBlendOperationAdd;
    info.colors[i].dst_alpha_blend_factor = WMTBlendFactorZero;
    info.colors[i].dst_rgb_blend_factor = WMTBlendFactorZero;
    info.colors[i].src_alpha_blend_factor = WMTBlendFactorOne;
    info.colors[i].src_rgb_blend_factor = WMTBlendFactorOne;
  }
  info.alpha_to_coverage_enabled = false;
  info.rasterization_enabled = true;
  info.raster_sample_count = 1;
  info.depth_pixel_format = WMTPixelFormatInvalid;
  info.stencil_pixel_format = WMTPixelFormatInvalid;
  info.logic_operation_enabled = false;
  info.logic_operation = WMTLogicOperationClear;

  info.input_primitive_topology = WMTPrimitiveTopologyClassUnspecified;
  info.max_tessellation_factor = 16.0f;
  info.tessellation_factor_step = WMTTessellationFactorStepFunctionConstant;
  info.tessellation_partition_mode = WMTTessellationPartitionModePow2;
  info.tessellation_output_winding_order = WMTWindingClockwise;

  info.vertex_function = NULL_OBJECT_HANDLE;
  info.fragment_function = NULL_OBJECT_HANDLE;
  info.immutable_vertex_buffers = 0;
  info.immutable_fragment_buffers = 0;
  info.binary_archive_for_serialization = NULL_OBJECT_HANDLE;
  info.binary_archives_for_lookup.set(nullptr);
  info.num_binary_archives_for_lookup = 0;
  info.fail_on_binary_archive_miss = false;
}

inline void
InitializeComputePipelineInfo(WMTComputePipelineInfo &info) {
  info.compute_function = NULL_OBJECT_HANDLE;
  info.binary_archive_for_serialization = NULL_OBJECT_HANDLE;
  info.binary_archives_for_lookup.set(nullptr);
  info.num_binary_archives_for_lookup = 0;
  info.fail_on_binary_archive_miss = false;
  info.padding = 0; // spec 05 clarification 23: every field set
  info.tgsize_is_multiple_of_sgwidth = false;
  info.immutable_buffers = 0;
  info.max_total_threads_per_threadgroup = 0; // spec 05 clarification 20: Metal's default
  info.padding_end = 0;
}

inline void
InitializeMeshRenderPipelineInfo(WMTMeshRenderPipelineInfo &info) {
  for (unsigned i = 0; i < 8; i++) {
    info.colors[i].pixel_format = WMTPixelFormatInvalid;
    info.colors[i].write_mask = WMTColorWriteMaskAll;
    info.colors[i].blending_enabled = false;
    info.colors[i].alpha_blend_operation = WMTBlendOperationAdd;
    info.colors[i].rgb_blend_operation = WMTBlendOperationAdd;
    info.colors[i].dst_alpha_blend_factor = WMTBlendFactorZero;
    info.colors[i].dst_rgb_blend_factor = WMTBlendFactorZero;
    info.colors[i].src_alpha_blend_factor = WMTBlendFactorOne;
    info.colors[i].src_rgb_blend_factor = WMTBlendFactorOne;
  }
  info.alpha_to_coverage_enabled = false;
  info.rasterization_enabled = true;
  info.raster_sample_count = 1;
  info.depth_pixel_format = WMTPixelFormatInvalid;
  info.stencil_pixel_format = WMTPixelFormatInvalid;
  info.logic_operation_enabled = false;
  info.logic_operation = WMTLogicOperationClear;

  info.object_function = NULL_OBJECT_HANDLE;
  info.mesh_function = NULL_OBJECT_HANDLE;
  info.fragment_function = NULL_OBJECT_HANDLE;
  info.immutable_object_buffers = 0;
  info.immutable_mesh_buffers = 0;
  info.immutable_fragment_buffers = 0;
  info.payload_memory_length = 0;
  info.mesh_tgsize_is_multiple_of_sgwidth = 0;
  info.object_tgsize_is_multiple_of_sgwidth = 0;
  info.binary_archive_for_serialization = NULL_OBJECT_HANDLE;
  info.binary_archives_for_lookup.set(nullptr);
  info.num_binary_archives_for_lookup = 0;
  info.fail_on_binary_archive_miss = false;
}

} // namespace WMT