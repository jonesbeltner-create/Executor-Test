#pragma once

#include <string>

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
  // call with the same state returns true without touching the VM.
  bool install(void* globalState, std::string* reason = nullptr);
  bool installed() const { return installedState_ != nullptr; }
  void* installedState() const { return installedState_; }

  // Globals registered by install(), in registration order.
  static const char* const* globalNames();

 private:
  LuauVm::Api api_;
  void* installedState_ = nullptr;
};

}  // namespace unitedone::executor
