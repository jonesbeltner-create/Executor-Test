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
// Every entry is optional: the runtime offset set supplies whatever the build
// exports under "Luau.<name>" ({ "kind": "rva", "value": ... }). The minimum
// for script execution is lua_newthread, luau_load, lua_resume/lua_pcall and
// luaL_tolstring; the environment bindings additionally use the push/table/
// value helpers below.
class LuauVm {
 public:
  using State = void;
  using CFunc = int (*)(State*);
  using Continuation = int (*)(State*, int);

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
    int (*gettop)(State*) = nullptr;
    int (*rawrunprotected)(State*, void*, void*) = nullptr;

    // Value / stack helpers used by the executor environment bindings.
    int (*type)(State*, int) = nullptr;
    const char* (*tostring)(State*, int, size_t*) = nullptr;  // lua_tolstring
    double (*tonumberx)(State*, int, int*) = nullptr;
    int (*tointegerx)(State*, int, int*) = nullptr;
    int (*toboolean)(State*, int) = nullptr;
    CFunc (*tocfunction)(State*, int) = nullptr;      // lua_tocfunction
    const void* (*topointer)(State*, int) = nullptr;  // lua_topointer
    void* (*touserdata)(State*, int) = nullptr;       // lua_touserdata
    State* (*tothread)(State*, int) = nullptr;        // lua_tothread
    int (*getreadonly)(State*, int) = nullptr;        // lua_getreadonly
    void (*setreadonly)(State*, int, int) = nullptr;  // lua_setreadonly
    void (*call)(State*, int, int) = nullptr;         // lua_call
    void (*insert)(State*, int) = nullptr;            // lua_insert
    int (*callyieldable)(State*, int, int) = nullptr; // lua_callyieldable
    void (*clonefunction)(State*, int) = nullptr;     // lua_clonefunction
    int (*next)(State*, int) = nullptr;               // lua_next
    const char* (*getupvalue)(State*, int, int) = nullptr;  // lua_getupvalue
    const char* (*setupvalue)(State*, int, int) = nullptr;  // lua_setupvalue
    void (*pushnil)(State*) = nullptr;
    void (*pushnumber)(State*, double) = nullptr;
    void (*pushinteger)(State*, int) = nullptr;
    const char* (*pushlstring)(State*, const char*, size_t) = nullptr;
    const char* (*pushstring)(State*, const char*) = nullptr;
    void (*pushcclosurek)(State*, CFunc, const char*, int, Continuation) = nullptr;
    void (*pushboolean)(State*, int) = nullptr;
    void (*pushvalue)(State*, int) = nullptr;
    void (*createtable)(State*, int, int) = nullptr;
    void (*getfield)(State*, int, const char*) = nullptr;
    void (*setfield)(State*, int, const char*) = nullptr;
    void (*rawget)(State*, int) = nullptr;
    void (*rawset)(State*, int) = nullptr;
    void (*rawgeti)(State*, int, int) = nullptr;
    void (*rawseti)(State*, int, int) = nullptr;
    int (*getmetatable)(State*, int) = nullptr;
    int (*setmetatable)(State*, int) = nullptr;
    void (*getfenv)(State*, int) = nullptr;
    int (*setfenv)(State*, int) = nullptr;
    void (*remove)(State*, int) = nullptr;
    void (*replace)(State*, int) = nullptr;

    // luaL_* helpers.
    int (*errorl)(State*, const char*, ...) = nullptr;
    int (*argerrorl)(State*, int, const char*) = nullptr;
    int (*typeerrorl)(State*, int, const char*) = nullptr;
    const char* (*checklstring)(State*, int, size_t*) = nullptr;
    double (*checknumber)(State*, int) = nullptr;
    int (*checkinteger)(State*, int) = nullptr;
    void (*checktype)(State*, int, int) = nullptr;
    void (*checkany)(State*, int) = nullptr;
    void (*checkstackl)(State*, int, const char*) = nullptr;
    int (*optinteger)(State*, int, int) = nullptr;
    const char* (*optlstring)(State*, int, const char*, size_t*) = nullptr;
    int (*getmetafield)(State*, int, const char*) = nullptr;
    int (*newmetatable)(State*, const char*) = nullptr;
    const char* (*typename_)(State*, int) = nullptr;
    void (*where)(State*, int) = nullptr;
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

  // Byte offset of lua_Callbacks::postresume inside global_State, from the
  // optional "Luau.CallbacksPostResume" offset (0 when not in the offset set).
  uint64_t postResumeOffset() const { return postResumeOffset_; }

  // Returns globalState + offset when that slot is readable and writable in
  // the target process, so callers never touch an offset that does not match
  // the binary.
  std::optional<uintptr_t> writableSlot(State* globalState, uint64_t offset) const;

 private:
  const Game* game_ = nullptr;
  Api api_{};
  std::vector<std::string> missing_;
  uint64_t postResumeOffset_ = 0;
};

}  // namespace unitedone
