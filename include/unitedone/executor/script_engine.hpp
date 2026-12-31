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
  virtual void* newThread(void* globalState) = 0;
  virtual int load(void* thread, std::string_view chunkName, std::string_view source) = 0;
  virtual int resume(void* thread, void* from, int argCount) = 0;
  virtual std::string lastError(void* thread) = 0;
  virtual int identity() const = 0;
  virtual void setIdentity(int identity) = 0;
};

// Real backend that calls the resolved Luau C API inside the game process.
class InProcessVmBackend : public VmBackend {
 public:
  explicit InProcessVmBackend(LuauVm vm, void* globalStateOverride = nullptr);

  bool available(std::string& reason) const override;
  bool prepare(void* globalState, std::string* reason) override;
  void* globalState() override;
  void* newThread(void* globalState) override;
  int load(void* thread, std::string_view chunkName, std::string_view source) override;
  int resume(void* thread, void* from, int argCount) override;
  std::string lastError(void* thread) override;
  int identity() const override { return identity_; }
  void setIdentity(int identity) override { identity_ = identity; }
  void setGlobalStateOverride(void* state) { globalStateOverride_ = state; }

  // When set, precompiled bytecode handed to load() has its opcodes rewritten
  // from standard Luau numbering to the build's wire numbering first.
  void setOpcodeMap(const OpcodeMap& map) { opcodeMap_ = map; }
  void clearOpcodeMap() { opcodeMap_.reset(); }
  const std::optional<OpcodeMap>& opcodeMap() const { return opcodeMap_; }

 private:
  LuauVm vm_;
  std::unique_ptr<LuauEnvironment> environment_;
  std::optional<OpcodeMap> opcodeMap_;
  void* globalStateOverride_ = nullptr;
  int identity_ = 2;
  std::string lastError_;
};

class ScriptEngine {
 public:
  explicit ScriptEngine(std::unique_ptr<VmBackend> backend);

  // Loads and runs Luau source or precompiled bytecode (luau_load accepts
  // bytecode on iOS Roblox; compile source with the matching Luau compiler).
  Result<ExecutionResult> execute(std::string_view source,
                                  std::string_view chunkName = "=unitedone");
  Result<ExecutionResult> executeBytecode(std::string_view bytecode,
                                          std::string_view chunkName = "=unitedone");

  VmBackend& backend() { return *backend_; }
  const VmBackend& backend() const { return *backend_; }

 private:
  std::unique_ptr<VmBackend> backend_;
};

}  // namespace unitedone::executor
