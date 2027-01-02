#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "unitedone/export.hpp"
#include "unitedone/fflags.hpp"
#include "unitedone/instance.hpp"
#include "unitedone/json.hpp"
#include "unitedone/luau.hpp"
#include "unitedone/offsets.hpp"
#include "unitedone/process.hpp"
#include "unitedone/signal.hpp"
#include "unitedone/taskscheduler.hpp"

namespace unitedone {

struct GameOptions {
  // Roblox stores children in a std::vector<std::shared_ptr<Instance>>
  // (16-byte elements, Instance* at +0). Override if a build differs.
  size_t childrenStride = 16;
  // TaskScheduler job list element stride (std::shared_ptr<Job>).
  size_t jobStride = 16;
  // By default attach() rejects an offset set whose platform does not match
  // the target process (e.g. PC offsets on iOS), which is the main cause of
  // instant crashes when injecting a mismatched build.
  bool allowPlatformMismatch = false;
};

struct SelfTestCheck {
  std::string name;
  bool ok = false;
  std::string detail;
};

struct SelfTestReport {
  bool ok = false;
  std::vector<SelfTestCheck> checks;

  Json toJson() const;
  std::string summary() const;
};

// Facade over the attached Roblox process: module bases, DataModel pointer
// chain, services, TaskScheduler, FFlags, Luau entry points and diagnostics.
class Game {
 public:
  static Result<Game> attach(Process& process, OffsetTable offsets, GameOptions options = {});

  Process& process() const { return *process_; }
  const OffsetTable& offsets() const { return offsets_; }
  const GameOptions& options() const { return options_; }
  uintptr_t mainBase() const { return mainBase_; }
  uintptr_t hyperionBase() const { return hyperionBase_; }
  size_t mainModuleSize() const { return mainModuleSize_; }
  size_t hyperionModuleSize() const { return hyperionModuleSize_; }
  Platform platform() const { return process_->platform(); }

  bool containsMainAddress(uintptr_t address) const;
  bool containsHyperionAddress(uintptr_t address) const;
  bool isExecutableAddress(uintptr_t address) const;

  std::optional<uintptr_t> fakeDataModel() const;
  std::optional<uintptr_t> dataModel() const;
  std::optional<uintptr_t> scriptContext() const;
  std::optional<uintptr_t> visualEngine() const;
  std::optional<uintptr_t> taskSchedulerAddress() const;
  std::optional<uintptr_t> flowEventsManager() const;

  std::optional<uint64_t> placeId() const;
  std::optional<bool> gameLoaded() const;
  std::optional<Instance> gameInstance() const;
  std::optional<Instance> service(std::string_view name) const;

  std::optional<uintptr_t> resolve(std::string_view path) const;
  std::optional<uintptr_t> resolveMainRva(std::string_view path) const;
  std::optional<uintptr_t> resolveHyperionRva(std::string_view path) const;
  // Resolves a global that points at an engine object: ObjectRva entries name
  // the object itself, Rva entries name the pointer slot holding it.
  std::optional<uintptr_t> resolvePointer(std::string_view path) const;
  std::optional<uint64_t> field(std::string_view path) const;

  template <typename Fn>
  std::optional<Fn> function(std::string_view path) const {
    auto address = resolve(path);
    if (!address) return std::nullopt;
    if (!isExecutableAddress(*address)) return std::nullopt;
    return reinterpret_cast<Fn>(makeFunctionPointer(*address));
  }

  std::optional<TaskScheduler> scheduler() const;
  FFlags fflags() const;
  LuauVm luau() const;

  // Polls until the DataModel pointer chain resolves or the timeout elapses.
  bool waitForDataModel(int timeoutMs) const;
  bool waitForGameLoaded(int timeoutMs) const;

  // Safe, read-only validation of the loaded offset set against the live
  // process. Never calls into game functions or writes memory.
  SelfTestReport runSelfTest() const;

  // True when it is safe to call into the game's Luau VM.
  bool executionReady(std::string* reason = nullptr) const;

 private:
  Game(Process* process, OffsetTable offsets, GameOptions options, uintptr_t mainBase,
       uintptr_t hyperionBase, size_t mainModuleSize, size_t hyperionModuleSize);

  Process* process_ = nullptr;
  OffsetTable offsets_;
  GameOptions options_;
  uintptr_t mainBase_ = 0;
  uintptr_t hyperionBase_ = 0;
  size_t mainModuleSize_ = 0;
  size_t hyperionModuleSize_ = 0;
};

}  // namespace unitedone
