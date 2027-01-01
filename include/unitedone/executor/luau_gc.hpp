#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#include "unitedone/luau.hpp"

namespace unitedone::executor::gc {

template <typename T>
inline T readAt(const void* base, uint64_t offset) {
  T value{};
  if (base) std::memcpy(&value, static_cast<const char*>(base) + offset, sizeof(T));
  return value;
}

// Reads a Roblox string object using the libc++ alternate layout used by the
// 2.751.1608 iOS build: short strings keep up to 22 characters inline with the
// size (bit 7 = is_long) in byte 23; long strings keep a data pointer at +0
// and the size at +8.
inline bool readString(const void* pointer, std::string* out, size_t maxLength = 4096) {
  if (!pointer) return false;
  const unsigned char* bytes = static_cast<const unsigned char*>(pointer);
  const unsigned char last = bytes[23];
  if ((last & 0x80u) != 0) {
    const char* data = readAt<const char*>(pointer, 0);
    const uint64_t size = readAt<uint64_t>(pointer, 8);
    if (!data || size == 0 || size > maxLength) return false;
    out->assign(data, static_cast<size_t>(size));
    return true;
  }
  const size_t size = static_cast<size_t>(last & 0x7fu);
  if (size > 22) return false;
  out->assign(reinterpret_cast<const char*>(pointer), size);
  return true;
}

// Enumerates every live GCObject in the Lua state's page-based GC heap
// (luaM_visitgco layout: page lists in global_State, fixed-size object slots
// per page). `fn(object, tt)` is called for each slot with a non-zero type tag.
template <typename Fn>
void forEachObject(const LuauVm::Layout& layout, void* state, Fn&& fn) {
  void* g = readAt<void*>(state, layout.stateGlobal);
  if (!g) return;
  auto visitPages = [&](void* head) {
    size_t guard = 0;
    while (head && guard++ < 1000000) {
      const char* page = static_cast<const char*>(head);
      void* next = readAt<void*>(page, layout.gcPageNext);
      const int32_t limit = readAt<int32_t>(page, layout.gcPageLimit);
      const int32_t stride = readAt<int32_t>(page, layout.gcPageStride);
      const int32_t offset = readAt<int32_t>(page, layout.gcPageOffset);
      const int32_t kind = readAt<int32_t>(page, layout.gcPageKind);
      if (stride >= 16 && stride <= 0x10000 && limit > 0x40 && offset % stride == 0) {
        const char* data = kind == 1 ? readAt<const char*>(page, layout.gcPageData) : page + 0x40;
        const int32_t n = (limit - 0x40) / stride;
        const int32_t slots = n - 1 - offset / stride;
        const char* first = data + stride + offset;
        for (int32_t i = 0; i < slots; ++i) {
          const char* object = first + static_cast<uint64_t>(i) * static_cast<uint64_t>(stride);
          const uint8_t tt = readAt<uint8_t>(object, 0);
          if (tt != 0) fn(object, tt);
        }
      }
      head = next;
    }
  };
  visitPages(readAt<void*>(g, layout.globalStatePages));
  visitPages(readAt<void*>(g, layout.globalStateLargePages));
}

}  // namespace unitedone::executor::gc
