#pragma once
// Changed for MYIOSDECK (spec 05 D5, H7; spec 07 A2: LGPL-2.1-or-later blocks from dxmt-d3d9
// v0.4-d3d9 (e8dd4c6), marked inline, see LICENSE-NOTES.md; spec 05 clarification 10: an
// LGPL-2.1-or-later block from steamac's DXMT patch 0023, marked inline; spec 05 clarification 33:
// two view accessors; clarification 71: the discard marks). Upstream: DXMT a3a6e8f, MIT.
// Changed for MYIOSDECK (spec 05 item 90: releasedByProgram; the depth rename pool bounded).
// Changed for MYIOSDECK (spec 05 item 91: machPort is the share-table key on iOS; import's found).
// Changed for MYIOSDECK (spec 07 clarification 16: a frontend's upload conversion kept per texture).
#include "Metal.hpp"
#include "dxmt_deptrack.hpp"
#include "dxmt_residency.hpp"
#include "dxmt_allocation.hpp"
#include "dxmt_pass_cuts.hpp" // spec 05 clarification 71
#include "rc/util_rc_ptr.hpp"
#include "thread.hpp"
#include "util_flags.hpp"

namespace dxmt {

enum class TextureAllocationFlag : uint32_t {
  GpuReadonly = 0,
  NoTracking = 0,
  GpuPrivate = 1,
  CpuInvisible = 1,
  CpuWriteCombined = 2,
  OwnedByCommandList = 3,
  GpuManaged = 4,
  Shared = 5,
};

typedef unsigned TextureViewKey;

struct TextureViewDescriptor {
  WMTPixelFormat format    : 24;
  WMTTextureType type      : 8;
  uint32_t firstMiplevel   : 4 = 0;
  uint32_t miplevelCount   : 4 = 1;
  uint32_t firstArraySlice : 12 = 0;
  uint32_t arraySize       : 12 = 1;
#ifdef DXMT_IOS
  /* Spec 05 H7: a view can carry its own component swizzle. */
  WMTTextureSwizzleChannels swizzle = {
      WMTTextureSwizzleRed, WMTTextureSwizzleGreen, WMTTextureSwizzleBlue, WMTTextureSwizzleAlpha
  };
#endif
};

#ifdef DXMT_IOS
inline bool
operator==(const WMTTextureSwizzleChannels &a, const WMTTextureSwizzleChannels &b) {
  return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}
#endif

class Texture;
class TextureAllocation;

class TextureView {
public:
  virtual ~TextureView() {};

  void incRef();
  void decRef();

  WMT::Reference<WMT::Texture> texture;
  uint64_t gpuResourceID;
  DXMT_RESOURCE_RESIDENCY_STATE residency{};
  TextureAllocation *allocation; // `TextureAllocation` holds strong reference to `TextureView`
  TextureViewKey key;

  TextureView(const TextureView &) = delete;
  TextureView(TextureView &&) = delete;
  TextureView &operator=(const TextureView &) = delete;
  TextureView &operator=(TextureView &&) = delete;
  TextureView(TextureAllocation *allocation);
  TextureView(TextureAllocation *allocation, TextureViewKey key, TextureViewDescriptor descriptor);

private:
  std::atomic<uint32_t> refcount_ = {0u};
};

class TextureViewRef : public Rc<TextureView> {
public:
  using Rc<TextureView>::Rc;

  WMT::Texture
  texture() const {
    if (!*this)
      return {};
    return ptr()->texture;
  }

  TextureViewRef &
  operator=(TextureView &ref) {
    return (*this = &ref);
  }
};

class TextureAllocation : public Allocation {
  friend class Texture;

  /**
   * notes on thread-safefy:
   * all states in `TextureAllocation` is either immutable or only accessed by `dxmt-encode-thread`
   */

public:

  WMT::Texture texture() const {
    return obj_;
  }

  /* spec 07: LGPL-2.1-or-later, from dxmt-d3d9 v0.4-d3d9 (e8dd4c6). The
     underlying linear MTLBuffer of a buffer-backed allocation (null for other
     allocations); the D3D9 frontend keeps its own reference for LockRect. */
  WMT::Buffer buffer() const {
    return buffer_;
  }

  /* LGPL-2.1-or-later, from steamac's DXMT patch 0023 (Jakey-Jakey): a linear texture
     is created from a buffer, which is the actual allocation for the residency set */
  WMT::Object
  residencyObject() const {
    if (buffer_ != nullptr)
      return buffer_;
    return obj_;
  }

  Flags<TextureAllocationFlag>
  flags() const {
    return flags_;
  }

  Texture *descriptor;
  void *mappedMemory;
  size_t placedLength = 0; // MYIOSDECK spec 06 round 2: the placed memory's length, for its ledger
  uint64_t allocatedBytes = 0; // MYIOSDECK spec 05 item 90: its size in the memory ledger (0 unknown)
  uint64_t gpuResourceID;
  mach_port_t machPort; // MYIOSDECK spec 05 item 91: on iOS the share table's key (0: not shared)
  EncoderDepKey depkey;

private:
  TextureAllocation(
      Texture *descriptor, WMT::Reference<WMT::Buffer> &&buffer, void *mapped_buffer, const WMTTextureInfo &info,
      unsigned bytes_per_row, Flags<TextureAllocationFlag> flags
  );
  TextureAllocation(
      Texture *descriptor, WMT::Reference<WMT::Texture> &&texture, const WMTTextureInfo &textureDescriptor,
      Flags<TextureAllocationFlag> flags
  );
  ~TextureAllocation();

  TextureAllocation(const TextureAllocation &) = delete;
  TextureAllocation(TextureAllocation &&) = delete;

  WMT::Reference<WMT::Texture> obj_;
  WMT::Reference<WMT::Buffer> buffer_;
  uint32_t version_ = 0;
  Flags<TextureAllocationFlag> flags_;
  std::vector<TextureViewRef> cached_view_;
};

class Texture {

public:
  void incRef();
  void decRef();

  TextureViewKey createView(TextureViewDescriptor const &descriptor);

  constexpr TextureAllocation *
  current() {
    return current_.ptr();
  }

  WMTTextureType
  textureType() const {
    return info_.type;
  }

  WMTPixelFormat
  pixelFormat() const {
    return info_.pixel_format;
  }

  WMTTextureType
  textureType(TextureViewKey view) {
    std::shared_lock<dxmt::shared_mutex> lock(mutex_);
    return viewDescriptors_[view].type;
  }

  WMTPixelFormat
  pixelFormat(TextureViewKey view) {
    std::shared_lock<dxmt::shared_mutex> lock(mutex_);
    return viewDescriptors_[view].format;
  }

  WMTTextureUsage
  usage() const {
    return info_.usage;
  }

  unsigned
  sampleCount() const {
    return info_.sample_count;
  }

  unsigned
  width() const {
    return info_.width;
  }

  unsigned
  height() const {
    return info_.height;
  }

  unsigned
  depth() const {
    return info_.depth;
  }

  unsigned
  width(TextureViewKey view) {
    std::shared_lock<dxmt::shared_mutex> lock(mutex_);
    return std::max(info_.width >> viewDescriptors_[view].firstMiplevel, 1u);
  }

  unsigned
  height(TextureViewKey view) {
    std::shared_lock<dxmt::shared_mutex> lock(mutex_);
    return std::max(info_.height >> viewDescriptors_[view].firstMiplevel, 1u);
  }

  /**
  \warning for cube texture, arrayLength() returns 1, while arrayLength(0) returns 6"
  */
  unsigned
  arrayLength() const {
    return info_.array_length;
  }

  unsigned
  arrayLength(TextureViewKey view) {
    std::shared_lock<dxmt::shared_mutex> lock(mutex_);
    return viewDescriptors_[view].arraySize;
  }

  /* MYIOSDECK spec 05 clarification 33: where a view starts in its texture, for the frame dump's
     per-subresource accounting */
  unsigned
  firstMiplevel(TextureViewKey view) {
    std::shared_lock<dxmt::shared_mutex> lock(mutex_);
    return viewDescriptors_[view].firstMiplevel;
  }

  unsigned
  firstArraySlice(TextureViewKey view) {
    std::shared_lock<dxmt::shared_mutex> lock(mutex_);
    return viewDescriptors_[view].firstArraySlice;
  }

  /* MYIOSDECK spec 07 clarification 16: how a frontend converts the texels it uploads into this
     texture, set once at creation (0: none; the Direct3D 9 frontend's d9bump::Kind) */
  uint32_t
  uploadConversion() const {
    return upload_conversion_;
  }

  void
  setUploadConversion(uint32_t conversion) {
    upload_conversion_ = conversion;
  }

  /* ---- spec 07: LGPL-2.1-or-later block, from dxmt-d3d9 v0.4-d3d9 (e8dd4c6)
     dxmt_texture.hpp ---- */
  unsigned
  depth(TextureViewKey view) {
    std::shared_lock<dxmt::shared_mutex> lock(mutex_);
    return std::max(info_.depth >> viewDescriptors_[view].firstMiplevel, 1u);
  }

  unsigned
  miplevelCount() const {
    return info_.mipmap_level_count;
  }

  /* The view of the whole texture: in this tree always the first one. */
  static constexpr TextureViewKey fullView = 0;
  /* ---- end of LGPL block ---- */

  Rc<TextureAllocation> allocate(Flags<TextureAllocationFlag> flags);
  /* MYIOSDECK spec 05 item 91: `found` (if given) receives the shared texture's own description
     (on iOS, `mach_port` is a share-table key) */
  Rc<TextureAllocation> import(mach_port_t mach_port, WMTTextureInfo *found = nullptr);

  TextureView &view(TextureViewKey key);
  TextureView &view(TextureViewKey key, TextureAllocation *allocation);

  TextureViewKey checkViewUseArray(TextureViewKey key, bool isArray);
  TextureViewKey checkViewUseFormat(TextureViewKey key, WMTPixelFormat format);

#ifdef DXMT_IOS
  /* Spec 05 H7: the same view key if the view already has this swizzle / mip
     range, otherwise a new (cached) view derived from it. Spec 07 uses these;
     d3d11 doesn't call them. */
  TextureViewKey checkViewUseSwizzle(TextureViewKey key, WMTTextureSwizzleChannels swizzle);
  TextureViewKey checkViewUseMipRange(TextureViewKey key, uint32_t firstMiplevel, uint32_t miplevelCount);
#endif

  Rc<TextureAllocation> rename(Rc<TextureAllocation> &&newAllocation);

  /* MYIOSDECK spec 05 item 90: the program has released the resource this is; whatever of it
     still lives in the memory ledger waits for the GPU. Called by the frontend's destructor. */
  void releasedByProgram();

  Texture(const WMTTextureInfo &info, WMT::Device device);

  Texture(unsigned bytes_per_image, unsigned bytes_per_row, const WMTTextureInfo &info, WMT::Device device);

#ifdef DXMT_IOS
  /* Spec 05 D5: number of top mip levels left out of the Metal texture.
     `info_` describes the physical texture; physical level p is logical level
     p + mipBias(). Set once, before the texture is used. */
  uint32_t
  mipBias() const {
    return mip_bias_;
  }

  void
  setMipBias(uint32_t bias) {
    mip_bias_ = bias;
  }

  /* Physical levels a copy couldn't fill (bit p = level p). */
  uint32_t
  lostLevels() const {
    return lost_levels_.load(std::memory_order_acquire);
  }

  bool
  isLevelLost(uint32_t level) const {
    return level < 32 && (lostLevels() & (1u << level));
  }

  void
  markLevelLost(uint32_t level) {
    if (level < 32)
      lost_levels_.fetch_or(1u << level, std::memory_order_acq_rel);
  }

  void
  clearLevelLost(uint32_t level) {
    if (level < 32)
      lost_levels_.fetch_and(~(1u << level), std::memory_order_acq_rel);
  }

  unsigned
  mipLevelCount() const {
    return info_.mipmap_level_count;
  }

  /* Minimum LOD for sampling through `view` so that it never starts at a lost level. */
  float lostLevelMinLod(TextureViewKey view);
#endif

  /* MYIOSDECK spec 05 clarification 71 (item 77): this texture's discarded subresources (keyed
     (0, level, slice)), kept with the texture so they go when it does. Touched on the encoding
     thread only. */
  DiscardMarks &
  discardMarks() {
    return discard_marks_;
  }

private:
  DiscardMarks discard_marks_;
#ifdef DXMT_IOS
  uint32_t mip_bias_ = 0;
  std::atomic<uint32_t> lost_levels_ = 0;
#endif
  void prepareAllocationViews(TextureAllocation* allocation);

  WMTTextureInfo info_;
  unsigned bytes_per_image_ = 0;
  unsigned bytes_per_row_ = 0;
  uint32_t upload_conversion_ = 0; // MYIOSDECK spec 07 clarification 16

  Rc<TextureAllocation> current_;
  uint32_t version_ = 0;
  std::atomic<uint32_t> refcount_ = {0u};

  std::vector<TextureViewDescriptor> viewDescriptors_;
  dxmt::shared_mutex mutex_;
  WMT::Device device_;
};

/* MYIOSDECK spec 05 item 90 (round 20's first fix). A single-subresource depth-stencil texture of
   Direct3D 11 gets a pool of up to 32 copies: each full clear within one command chunk renames it
   to the next copy, and the copies are kept for the texture's life. On iOS the copies are bounded:
   one pool's (the first included) to kRenamePoolBytes, and every pool's beyond their first to
   kRenameExtraBytes in all. Past either, a clear takes a copy the pool already has, as a texture
   without a pool clears in place. DXMT_DEPTH_RENAME_CAP=0 gives upstream's 32. */
constexpr uint64_t kRenamePoolBytes = 64ull << 20;
constexpr uint64_t kRenameExtraBytes = 256ull << 20;

/* Whether a pool that has made `made` copies of `copy_bytes` each may make one more, while all
   pools' extra copies hold `extra_in_use` bytes. The first copy is always made. */
inline bool
RenamePoolMayGrow(unsigned made, uint64_t copy_bytes, uint64_t extra_in_use) {
  if (made == 0)
    return true;
  if (uint64_t(made + 1) * copy_bytes > kRenamePoolBytes)
    return false;
  return extra_in_use + copy_bytes <= kRenameExtraBytes;
}

class RenamableTexturePool {
public:
  void incRef();
  void decRef();
  Rc<TextureAllocation> getNext(uint64_t frame_);

  RenamableTexturePool(Texture *texture, size_t capacity,Flags<TextureAllocationFlag> allocation_flags);
  ~RenamableTexturePool(); // MYIOSDECK spec 05 item 90: gives its extra copies' bytes back

  /* MYIOSDECK spec 05 item 90: the copies made so far, and all pools' extra copies' bytes */
  unsigned
  copiesMade() const {
    return made_;
  }
  static uint64_t extraBytesInUse();

private:
  bool reserveCopy(); // item 90: whether one more copy fits the budgets (and takes its bytes)

  Rc<Texture> texture_;
  std::vector<Rc<TextureAllocation>> allocations_;
  uint64_t last_frame_ = 0;
  Flags<TextureAllocationFlag> allocation_flags_;
  unsigned capacity_;
  unsigned current_index_ = 0;
  unsigned made_ = 0;         // item 90: copies made (slots fill in order)
  uint64_t extra_bytes_ = 0;  // item 90: bytes of this pool's copies beyond the first
  std::atomic<uint32_t> refcount_ = {0u};
};

} // namespace dxmt