#pragma once

#include <memory>
#include <string_view>
#include <vector>

#include "unitedone/process.hpp"

namespace unitedone {

// External process backend for Windows (used for desktop testing and the
// Windows build of the core). On other platforms open() returns kUnsupported.
class WindowsProcess : public Process {
 public:
  static Result<std::unique_ptr<WindowsProcess>> open(int pid);
  ~WindowsProcess() override;

  int pid() const { return pid_; }
  Platform platform() const override { return Platform::Windows; }
  bool isAlive() const override;
  bool readMemory(uintptr_t address, void* out, size_t size) const override;
  bool writeMemory(uintptr_t address, const void* in, size_t size) override;
  std::vector<MemoryRegion> memoryRegions() const override;
  std::vector<ModuleInfo> modules() const override;

 private:
  WindowsProcess(int pid, void* handle);
  int pid_ = 0;
  void* handle_ = nullptr;
};

}  // namespace unitedone
