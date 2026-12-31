#pragma once

#include <optional>
#include <string>

#include "unitedone/bytecode.hpp"
#include "unitedone/export.hpp"
#include "unitedone/luau.hpp"

namespace unitedone::executor {

// Installs UnitedOne's C closures into a Lua state's globals table through the
// resolved Luau C API. The closures are thin wrappers over the API so scripts
// can call back into the executor (the first step towards the UNC/sUNC
// environment library).
class LuauEnvironment {
 public:
  explicit LuauEnvironment(LuauVm::Api api);
  ~LuauEnvironment();

  LuauEnvironment(const LuauEnvironment&) = delete;
  LuauEnvironment& operator=(const LuauEnvironment&) = delete;

  // Registers the globals on `globalState` (a lua_State*). Idempotent: a second
  // call with the same state returns true without touching the VM. loadstring
  // is only registered when the build provides lua_load and the stack helpers
  // it needs.
  bool install(void* globalState, std::string* reason = nullptr);
  bool installed() const { return installedState_ != nullptr; }
  void* installedState() const { return installedState_; }

  // Opcode map used by loadstring() to encode freshly compiled chunks for the
  // build. When unset, compiled bytecode is loaded with standard opcodes.
  void setOpcodeMap(std::optional<OpcodeMap> map) { opcodeMap_ = std::move(map); }
  const std::optional<OpcodeMap>& opcodeMap() const { return opcodeMap_; }

  // Globals registered by install(), in registration order.
  static const char* const* globalNames();

 private:
  LuauVm::Api api_;
  std::optional<OpcodeMap> opcodeMap_;
  void* installedState_ = nullptr;
};

}  // namespace unitedone::executor
