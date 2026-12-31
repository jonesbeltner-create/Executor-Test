#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

#include "unitedone/bytecode.hpp"
#include "unitedone/export.hpp"
#include "unitedone/executor/environment.hpp"
#include "unitedone/executor/filesystem.hpp"
#include "unitedone/luau.hpp"

namespace unitedone::executor {

// Installs UnitedOne's C closures into a Lua state's globals table through the
// resolved Luau C API. The closures are thin wrappers over the API so scripts
// can call back into the executor (the UNC/sUNC environment library).
//
// Scripts run with a dedicated executor environment table (getgenv) whose
// __index metatable falls through to the game's globals (getrenv).
class LuauEnvironment {
 public:
  explicit LuauEnvironment(LuauVm::Api api);
  ~LuauEnvironment();

  LuauEnvironment(const LuauEnvironment&) = delete;
  LuauEnvironment& operator=(const LuauEnvironment&) = delete;

  // Registers the globals on `globalState` (a lua_State*). Idempotent: a second
  // call with the same state returns true without touching the VM. Optional
  // groups (loadstring, introspection, raw metatables, filesystem) are only
  // registered when the build provides the entry points they need.
  bool install(void* globalState, std::string* reason = nullptr);
  bool installed() const { return installedState_ != nullptr; }
  void* installedState() const { return installedState_; }

  // True once the executor environment table (getgenv) exists in the globals.
  bool hasGlobalEnv() const { return globalEnvReady_; }
  // Sets the executor environment table as the fenv of the function on top of
  // `thread`'s stack (the chunk lua_load just produced). Returns false when
  // the table or lua_setfenv is unavailable, leaving the chunk unchanged.
  bool applyGlobalEnvironment(void* thread);

  // Sandboxed filesystem backing readfile/writefile/listfiles/... (not owned;
  // the closures read the current workspace on every call).
  void setFilesystem(SandboxFilesystem* filesystem) { filesystem_ = filesystem; }
  SandboxFilesystem* filesystem() const { return filesystem_; }

  // Platform integrations for setclipboard/getclipboard/isrbxactive/request.
  // Empty handlers mean the capability is unavailable and the closure raises.
  struct Platform {
    std::function<std::string()> readClipboard;
    std::function<bool(std::string_view)> writeClipboard;
    std::function<bool()> isActive;
    // Performs an HTTP request; returns false and fills *error on transport
    // failure (non-2xx statuses are still successful requests).
    std::function<bool(const HttpRequest&, HttpResponse&, std::string&)> httpRequest;
  };
  void setPlatform(Platform platform) { platform_ = std::move(platform); }
  const Platform& platform() const { return platform_; }

  // Threads created by the executor (checkcaller) and closures loaded by it
  // (isexecutorclosure).
  void registerThread(void* thread) { executorThreads_.insert(thread); }
  bool isExecutorThread(void* thread) const {
    return thread && executorThreads_.count(thread) != 0;
  }
  void registerClosure(const void* closure) {
    if (closure) executorClosures_.insert(closure);
  }
  bool isExecutorClosure(const void* closure) const {
    return closure && executorClosures_.count(closure) != 0;
  }

  // Opcode map used by loadstring() to encode freshly compiled chunks for the
  // build. When unset, compiled bytecode is loaded with standard opcodes.
  void setOpcodeMap(std::optional<OpcodeMap> map) { opcodeMap_ = std::move(map); }
  const std::optional<OpcodeMap>& opcodeMap() const { return opcodeMap_; }

  // Object layout used by the debug proto helpers (debug.getconstants/...).
  // Defaults match the 2.751.1608 build; the runtime overrides them from the
  // "Luau.<Name>" offset entries.
  void setLayout(const LuauVm::Layout& layout) { layout_ = layout; }
  const LuauVm::Layout& layout() const { return layout_; }

  // Globals registered by install(), in registration order.
  static const char* const* globalNames();

 private:
  LuauVm::Api api_;
  std::optional<OpcodeMap> opcodeMap_;
  LuauVm::Layout layout_;
  void* installedState_ = nullptr;
  SandboxFilesystem* filesystem_ = nullptr;
  Platform platform_;
  bool globalEnvReady_ = false;
  std::unordered_set<void*> executorThreads_;
  std::unordered_set<const void*> executorClosures_;
};

}  // namespace unitedone::executor
