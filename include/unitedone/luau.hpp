#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "unitedone/export.hpp"

namespace unitedone {

class Game;

// Resolved Luau C API entry points for the target build.
//
// The reference dump lists the Luau functions below except lua_newthread and
// lua_settop, which can be supplied through the runtime offset set
// ("Luau.lua_newthread": { "kind": "rva", "value": ... }).
class LuauVm {
 public:
  using State = void;

  struct Api {
    State* (*newthread)(State*) = nullptr;
    int (*load)(State*, const char*, const char*, size_t, int) = nullptr;
    int (*resume)(State*, State*, int) = nullptr;
    int (*pcall)(State*, int, int, int) = nullptr;
    int (*error)(State*) = nullptr;
    int (*checkstack)(State*, int) = nullptr;
    int (*pushthread)(State*) = nullptr;
    State* (*newstate)(void*, void*) = nullptr;
    const char* (*tolstring)(State*, int, size_t*) = nullptr;
    void (*settop)(State*, int) = nullptr;
    int (*rawrunprotected)(State*, void*, void*) = nullptr;
  };

  static LuauVm fromGame(const Game& game);

  bool valid() const { return game_ != nullptr; }
  const Api& api() const { return api_; }
  const std::vector<std::string>& missing() const { return missing_; }
  bool isInProcess() const;

  // Entry points that are resolved but do not point into executable memory
  // (wrong offset set / wrong binary). Calling them would crash the game.
  std::vector<std::string> invalidEntryPoints() const;

  // Global Lua state discovery. Uses optional field offsets
  // "ScriptContext.GlobalState" (preferred), "ScriptContext.GlobalStateXor"
  // (pointer XOR-obfuscated with the low 32 bits of its own address) or
  // "DataModel.GlobalState".
  std::optional<State*> globalState() const;

 private:
  const Game* game_ = nullptr;
  Api api_{};
  std::vector<std::string> missing_;
};

}  // namespace unitedone
