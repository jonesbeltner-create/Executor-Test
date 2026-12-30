#pragma once

#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "unitedone/process.hpp"

namespace unitedone {

// External process backend for Android (and Linux): /proc/<pid>/maps plus
// process_vm_readv/process_vm_writev with a /proc/<pid>/mem fallback.
class AndroidProcess : public Process {
 public:
  static Result<std::unique_ptr<AndroidProcess>> open(int pid);
  explicit AndroidProcess(int pid);
  ~AndroidProcess() override;

  int pid() const { return pid_; }
  Platform platform() const override { return Platform::Android; }
  bool isAlive() const override;
  bool readMemory(uintptr_t address, void* out, size_t size) const override;
  bool writeMemory(uintptr_t address, const void* in, size_t size) override;
  std::vector<MemoryRegion> memoryRegions() const override;
  std::vector<ModuleInfo> modules() const override;
  std::optional<ModuleInfo> module(std::string_view name) const override;

 private:
  bool readProcMem(uintptr_t address, void* out, size_t size) const;
  bool writeProcMem(uintptr_t address, const void* in, size_t size);
  std::vector<ModuleInfo> modulesFromMaps() const;

  int pid_ = 0;
  int memFd_ = -1;
};

}  // namespace unitedone
