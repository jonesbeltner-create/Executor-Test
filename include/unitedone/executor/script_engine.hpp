#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "unitedone/bytecode.hpp"
#include "unitedone/export.hpp"
#include "unitedone/executor/luau_env.hpp"
#include "unitedone/luau.hpp"
#include "unitedone/status.hpp"

namespace unitedone::executor {

struct DispatchRequest;
class VmThreadDispatcher;

struct ExecutionResult {
  bool success = false;
  int status = 0;  // 0 = ok, 1 = yielded, >1 = error
  bool yielded = false;
  std::string message;
  std::string chunkName;
};

// Abstract VM layer for the script pipeline; on device it is backed by the
// in-process Luau C API resolved from the offset table.
class VmBackend {
 public:
  virtual ~VmBackend() = default;

  virtual bool available(std::string& reason) const = 0;
  // Called once per execution before a thread is created; installs the
  // executor environment (globals) into the Lua state.
  virtual bool prepare(void* globalState, std::string* reason) {
    (void)globalState;
    (void)reason;
    return true;
  }
  virtual void* globalState() = 0;
  // `from` is the game thread whose resumption triggered this execution (null when
  // running without dispatch); the in-process backend creates the executor
  // thread from it so the thread inherits the game thread's script context.
  virtual void* newThread(void* globalState, void* from) = 0;
  virtual int load(void* thread, std::string_view chunkName, std::string_view source) = 0;
  // Prepares a source payload for dispatch on the caller's thread instead of
  // the game's script thread (the in-process backend compiles source here so
  // a large script does not stall the game's Lua while it compiles). Returns
  // the payload to hand to load(); fills *error and returns an empty view when
  // the source does not compile.
  virtual std::string_view preparePayload(std::string_view payload, std::string* error) {
    (void)error;
    return payload;
  }
  virtual int resume(void* thread, void* from, int argCount) = 0;
  virtual std::string lastError(void* thread) = 0;
  // Extra context about how the last resume() handed the chunk to the game,
  // shown in the executor console next to "finished". Empty for the normal
  // scheduler-thread path.
  virtual std::string resumeNote() const { return {}; }
  // Runs on the VM thread on every script resumption; the in-process backend
  // uses it as the watchdog for chunks queued through task.defer.
  virtual void tick() {}
  // Runs the task.spawn / coroutine diagnostics on the VM thread and returns a
  // text report (POST /probe).
  virtual std::string probe(void* from) {
    (void)from;
    return {};
  }
  virtual int identity() const = 0;
  virtual void setIdentity(int identity) = 0;
  // Address of the global state's lua_Callbacks::postresume slot when the
  // backend can route execution onto the game's VM thread; nullopt means
  // scripts run on the calling thread.
  virtual std::optional<uintptr_t> dispatchSlot(void* globalState) {
    (void)globalState;
    return std::nullopt;
  }
};

// Real backend that calls the resolved Luau C API inside the game process.
class InProcessVmBackend : public VmBackend {
 public:
  explicit InProcessVmBackend(LuauVm vm, void* globalStateOverride = nullptr);

  bool available(std::string& reason) const override;
  bool prepare(void* globalState, std::string* reason) override;
  void* globalState() override;
  void* newThread(void* globalState, void* from) override;
  int load(void* thread, std::string_view chunkName, std::string_view source) override;
  std::string_view preparePayload(std::string_view payload, std::string* error) override;
  int resume(void* thread, void* from, int argCount) override;
  std::string lastError(void* thread) override;
  std::string resumeNote() const override;
  void tick() override;
  std::string probe(void* from) override;
  std::optional<uintptr_t> dispatchSlot(void* globalState) override;
  int identity() const override { return identity_; }
  void setIdentity(int identity) override { identity_ = identity; }
  void setGlobalStateOverride(void* state) { globalStateOverride_ = state; }

  // When set, precompiled bytecode handed to load() has its opcodes rewritten
  // from standard Luau numbering to the build's wire numbering first.
  void setOpcodeMap(const OpcodeMap& map) { opcodeMap_ = map; }
  void clearOpcodeMap() { opcodeMap_.reset(); }
  const std::optional<OpcodeMap>& opcodeMap() const { return opcodeMap_; }

  // Sandboxed filesystem exposed to scripts as readfile/writefile/... (not
  // owned; read at call time, so setWorkspace can happen after prepare).
  void setFilesystem(SandboxFilesystem* filesystem) { filesystem_ = filesystem; }

 private:
  LuauVm vm_;
  std::unique_ptr<LuauEnvironment> environment_;
  std::optional<OpcodeMap> opcodeMap_;
  SandboxFilesystem* filesystem_ = nullptr;
  void* globalStateOverride_ = nullptr;
  int identity_ = 8;
  bool runnerInstalled_ = false;
  std::string lastError_;
  std::string preparedBytecode_;
  std::string lastRunnerPath_ = "inline";
};

class ScriptEngine {
 public:
  explicit ScriptEngine(std::unique_ptr<VmBackend> backend);
  ~ScriptEngine();

  // Loads and runs Luau source or precompiled bytecode (luau_load accepts
  // bytecode on iOS Roblox; source is compiled in-process).
  Result<ExecutionResult> execute(std::string_view source,
                                  std::string_view chunkName = "=unitedone");
  Result<ExecutionResult> executeBytecode(std::string_view bytecode,
                                          std::string_view chunkName = "=unitedone");
  // Diagnostic probe (POST /probe): why a spawned executor thread does or
  // does not run its function.
  Result<ExecutionResult> probe();

  // How long execute() waits for the game's VM thread when dispatch is active
  // (the backend exposes a dispatch slot for the current global state).
  void setDispatchTimeoutMs(int timeoutMs) { dispatchTimeoutMs_ = timeoutMs; }
  int dispatchTimeoutMs() const { return dispatchTimeoutMs_; }
  bool dispatchInstalled() const;
  // Runs the VM hook body on the calling thread (the VM thread on device).
  void onVmPostResume(void* thread);

  VmBackend& backend() { return *backend_; }
  const VmBackend& backend() const { return *backend_; }

 private:
  Result<ExecutionResult> run(std::string_view payload, std::string_view chunkName);
  Result<ExecutionResult> executeOnThread(const DispatchRequest& request, void* fromThread);
  bool ensureDispatcher();

  std::unique_ptr<VmBackend> backend_;
  std::unique_ptr<VmThreadDispatcher> dispatcher_;
  int dispatchTimeoutMs_ = 8000;
};

}  // namespace unitedone::executor
