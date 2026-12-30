#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "unitedone/export.hpp"
#include "unitedone/platform.hpp"
#include "unitedone/status.hpp"

namespace unitedone {

enum Protection : uint32_t {
  kProtNone = 0,
  kProtRead = 1u << 0,
  kProtWrite = 1u << 1,
  kProtExec = 1u << 2,
};

struct MemoryRegion {
  uintptr_t start = 0;
  uintptr_t end = 0;
  uint32_t protection = 0;

  bool readable() const { return (protection & kProtRead) != 0; }
  bool writable() const { return (protection & kProtWrite) != 0; }
  bool executable() const { return (protection & kProtExec) != 0; }
  size_t size() const { return end > start ? static_cast<size_t>(end - start) : 0; }

  bool contains(uintptr_t address, size_t length = 1) const {
    if (length == 0) return address >= start && address <= end;
    return address >= start && address <= end && length <= end - address;
  }
};

// Platform independent memory access interface.
class Process {
 public:
  virtual ~Process() = default;

  virtual Platform platform() const = 0;
  virtual bool isAlive() const = 0;
  virtual bool readMemory(uintptr_t address, void* out, size_t size) const = 0;
  virtual bool writeMemory(uintptr_t address, const void* in, size_t size) = 0;
  virtual std::vector<MemoryRegion> memoryRegions() const = 0;
  virtual std::vector<ModuleInfo> modules() const = 0;

  virtual std::optional<ModuleInfo> module(std::string_view name) const;
  virtual bool isSelf() const { return false; }

  template <typename T>
  std::optional<T> read(uintptr_t address) const {
    T value{};
    if (!readMemory(address, &value, sizeof(T))) return std::nullopt;
    return value;
  }

  template <typename T>
  bool write(uintptr_t address, const T& value) {
    return writeMemory(address, &value, sizeof(T));
  }

  std::optional<uintptr_t> readPointer(uintptr_t address) const;
  std::optional<std::string> readBytes(uintptr_t address, size_t size) const;
  std::optional<std::string> readCString(uintptr_t address, size_t maxLength = 1024) const;

  bool isReadable(uintptr_t address, size_t length = 1) const;
  bool isWritable(uintptr_t address, size_t length = 1) const;
  std::optional<MemoryRegion> regionAt(uintptr_t address) const;
};

// Reads a Roblox string object (libc++ std::string layout used by mobile
// builds: byte 0 = short-size<<1 | is_long, long data pointer at +0x8, size at
// +0x10; falls back to MSVC std::string layout and pointer-to-string).
U1_API std::optional<std::string> readRobloxString(const Process& process, uintptr_t address,
                                                   uintptr_t dataPointerOffset = 8,
                                                   size_t maxLength = 4096);

// Opens a process by pid. pid <= 0 or the current pid returns the in-process
// backend (used when UnitedOne is injected as a dylib / .so).
U1_API Result<std::unique_ptr<Process>> openProcess(int pid);
U1_API int currentProcessId();

}  // namespace unitedone
