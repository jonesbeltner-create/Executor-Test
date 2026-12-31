#include "unitedone/executor/luau_env.hpp"

#include <cstddef>

#include "unitedone/luau_compiler.hpp"

namespace unitedone::executor {

namespace {

using State = LuauVm::State;

// Luau pseudo-indices (luaconf.h: LUAI_MAXCSTACK = 8000).
constexpr int kRegistryIndex = -10000;
constexpr int kGlobalsIndex = -10002;

const LuauVm::Api* g_api = nullptr;
const LuauEnvironment* g_env = nullptr;

int u1Version(State* L) {
  g_api->pushstring(L, "1.0");
  return 1;
}

int u1Echo(State* L) {
  size_t length = 0;
  const char* text = g_api->checklstring(L, 1, &length);
  g_api->pushlstring(L, text, length);
  return 1;
}

int u1Add(State* L) {
  const int a = g_api->checkinteger(L, 1);
  const int b = g_api->checkinteger(L, 2);
  g_api->pushinteger(L, a + b);
  return 1;
}

int u1IsEnabled(State* L) {
  g_api->pushboolean(L, 1);
  return 1;
}

int u1GetGenv(State* L) {
  g_api->pushvalue(L, kGlobalsIndex);
  return 1;
}

int u1GetRenV(State* L) {
  g_api->pushvalue(L, kGlobalsIndex);
  return 1;
}

int u1TypeOf(State* L) {
  g_api->checkany(L, 1);
  const char* name = g_api->typename_(L, 1);
  g_api->pushstring(L, name ? name : "unknown");
  return 1;
}

int u1LoadString(State* L) {
  size_t length = 0;
  const char* text = g_api->checklstring(L, 1, &length);
  std::string source(text ? text : "", length);
  size_t nameLength = 0;
  const char* name = g_api->optlstring(L, 2, "=loadstring", &nameLength);
  std::string chunkName(name ? name : "=loadstring", nameLength);

  // Roblox's loadstring defaults: baseline optimization with line info so
  // runtime errors report line numbers.
  LuauCompileResult compiled = compileLuauSource(source, 1, 1);
  if (!compiled.ok) {
    g_api->pushnil(L);
    g_api->pushlstring(L, compiled.error.data(), compiled.error.size());
    return 2;
  }
  std::string chunk = std::move(compiled.bytecode);
  if (g_env && g_env->opcodeMap() && g_env->opcodeMap()->valid()) {
    if (auto encoded = encodeBytecodeForBuild(chunk, *g_env->opcodeMap())) {
      chunk = std::move(*encoded);
    }
  }
  const int status = g_api->load(L, chunkName.c_str(), chunk.data(), chunk.size(), 0);
  if (status == 0) return 1;

  size_t errorLength = 0;
  const char* errorText = g_api->tolstring(L, -1, &errorLength);
  std::string message(errorText ? errorText : "loadstring failed", errorLength);
  // Stack is [error, message]; turn it into [nil, message].
  g_api->pushnil(L);
  g_api->replace(L, -3);
  return 2;
}

struct GlobalBinding {
  const char* name;
  LuauVm::CFunc function;
};

constexpr GlobalBinding kBindings[] = {
    {"unitedone_version", u1Version},
    {"unitedone_echo", u1Echo},
    {"unitedone_add", u1Add},
    {"unitedone_enabled", u1IsEnabled},
    {"unitedone_typeof", u1TypeOf},
    {"getgenv", u1GetGenv},
    {"getrenv", u1GetRenV},
};

bool hasLoadStringApi(const LuauVm::Api& api) {
  return api.load && api.tolstring && api.pushnil && api.replace && api.optlstring;
}

}  // namespace

LuauEnvironment::LuauEnvironment(LuauVm::Api api) : api_(api) {}

LuauEnvironment::~LuauEnvironment() {
  if (g_env == this) g_env = nullptr;
  if (g_api == &api_) g_api = nullptr;
}

const char* const* LuauEnvironment::globalNames() {
  static const char* names[] = {
      "unitedone_version", "unitedone_echo", "unitedone_add",
      "unitedone_enabled", "unitedone_typeof", "getgenv",
      "getrenv",            "loadstring",         nullptr,
  };
  return names;
}

bool LuauEnvironment::install(void* globalState, std::string* reason) {
  if (!globalState) {
    if (reason) *reason = "no Lua state";
    return false;
  }
  if (installedState_ == globalState) return true;
  if (!api_.pushcclosurek || !api_.setfield || !api_.pushstring || !api_.checklstring ||
      !api_.pushlstring || !api_.checkinteger || !api_.pushinteger || !api_.pushboolean ||
      !api_.pushvalue || !api_.checkany || !api_.typename_) {
    if (reason) {
      *reason =
          "missing Luau C API entry points for the executor environment "
          "(lua_pushcclosurek / lua_setfield / lua_pushstring / lua_pushlstring / "
          "lua_checklstring / luaL_checkinteger / lua_pushinteger / lua_pushboolean / "
          "lua_pushvalue / luaL_checkany / luaL_typename)";
    }
    return false;
  }
  g_api = &api_;
  g_env = this;
  State* L = static_cast<State*>(globalState);
  for (const GlobalBinding& binding : kBindings) {
    api_.pushcclosurek(L, binding.function, binding.name, 0, nullptr);
    api_.setfield(L, kGlobalsIndex, binding.name);
  }
  if (hasLoadStringApi(api_)) {
    api_.pushcclosurek(L, u1LoadString, "loadstring", 0, nullptr);
    api_.setfield(L, kGlobalsIndex, "loadstring");
  }
  installedState_ = globalState;
  return true;
}

}  // namespace unitedone::executor
