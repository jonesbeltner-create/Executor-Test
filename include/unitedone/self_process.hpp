#pragma once

#include <chrono>
#include <mutex>
#include <vector>

#include "unitedone/process.hpp"

namespace unitedone {

// In-process backend used when UnitedOne runs inside the game process
// (injected dylib on iOS, injected .so on Android, DLL on Windows).
class SelfProcess : public Process {
 public:
  SelfProcess() = default;

  Platform platform() const override { return hostPlatform(); }
  bool isAlive() const override { return true; }
  bool readMemory(uintptr_t address, void* out, size_t size) const override;
  bool writeMemory(uintptr_t address, const void* in, size_t size) override;
  std::vector<MemoryRegion> memoryRegions() const override;
  std::vector<ModuleInfo> modules() const override { return listLoadedModules(); }
  bool isSelf() const override { return true; }

 private:
  bool regionAllows(uintptr_t address, size_t size, bool forWrite) const;

  mutable std::mutex mutex_;
  mutable std::vector<MemoryRegion> cache_;
  mutable bool cacheReady_ = false;
  mutable std::chrono::steady_clock::time_point cacheTime_{};
};

}  // namespace unitedone
