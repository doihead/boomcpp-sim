#pragma once
// Lane access into the generated port structs: the fields of lane w of a lane-indexed port group
// (io_..._<w>_...) sit at a fixed stride (in uint64_t slots) after the same field of lane 0.
#include <cstdint>
#include <cstddef>

namespace lsu {
template <class T> static inline T& lane(T& f0, size_t stride, int w) {
  return *reinterpret_cast<T*>(reinterpret_cast<uint64_t*>(&f0) + stride * (size_t)w);
}
template <class T> static inline const T& lane(const T& f0, size_t stride, int w) {
  return *reinterpret_cast<const T*>(reinterpret_cast<const uint64_t*>(&f0) + stride * (size_t)w);
}
}  // namespace lsu

// Stride of a lane group: (offset of the first field after the group - offset of lane 0's first field) / n.
#define LSU_LANE_STRIDE(T, first0, after, n) \
  ((offsetof(T, after) - offsetof(T, first0)) / sizeof(uint64_t) / (size_t)(n))
#define LSU_LANE_CHECK(T, first0, after, n) \
  static_assert((offsetof(T, after) - offsetof(T, first0)) % (sizeof(uint64_t) * (size_t)(n)) == 0, #first0)
