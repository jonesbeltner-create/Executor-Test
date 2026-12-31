#include "unitedone/executor/luau_env.hpp"

#include <cstddef>
#include <string>
#include <string_view>

#include "unitedone/luau_compiler.hpp"

namespace unitedone::executor {

namespace {

using State = LuauVm::State;

// Luau pseudo-indices (luaconf.h: LUAI_MAXCSTACK = 8000).
constexpr int kGlobalsIndex = -10002;

// Lua type tags (lua.h).
constexpr int kTypeNil = 0;
constexpr int kTypeBoolean = 1;
constexpr int kTypeTable = 6;
constexpr int kTypeFunction = 7;

// Key holding the executor environment table (getgenv) in the game globals.
constexpr const char* kGenvKey = "__unitedone_genv";

const LuauVm::Api* g_api = nullptr;
LuauEnvironment* g_env = nullptr;

int raise(State* L, const std::string& message) {
  g_api->pushlstring(L, message.data(), message.size());
  return g_api->error(L);
}

void registerGlobal(State* L, LuauVm::CFunc function, const char* name) {
  g_api->pushcclosurek(L, function, name, 0, nullptr);
  if (g_api->topointer && g_env) g_env->registerClosure(g_api->topointer(L, -1));
  g_api->setfield(L, kGlobalsIndex, name);
}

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
  if (g_env && g_env->hasGlobalEnv() && g_api->getfield) {
    g_api->getfield(L, kGlobalsIndex, kGenvKey);
    return 1;
  }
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
  if (status == 0) {
    if (g_env) {
      if (g_api->topointer) g_env->registerClosure(g_api->topointer(L, -1));
      g_env->applyGlobalEnvironment(L);
    }
    return 1;
  }

  size_t errorLength = 0;
  const char* errorText = g_api->tolstring(L, -1, &errorLength);
  std::string message(errorText ? errorText : "loadstring failed", errorLength);
  // Stack is [error, message]; turn it into [nil, message].
  g_api->pushnil(L);
  g_api->replace(L, -3);
  return 2;
}

int u1CheckCaller(State* L) {
  g_api->pushboolean(L, g_env && g_env->isExecutorThread(L) ? 1 : 0);
  return 1;
}

int u1IsCClosure(State* L) {
  g_api->checkany(L, 1);
  g_api->pushboolean(L, g_api->tocfunction(L, 1) != nullptr ? 1 : 0);
  return 1;
}

int u1IsLClosure(State* L) {
  g_api->checkany(L, 1);
  const bool luaClosure =
      g_api->type(L, 1) == kTypeFunction && g_api->tocfunction(L, 1) == nullptr;
  g_api->pushboolean(L, luaClosure ? 1 : 0);
  return 1;
}

int u1IsExecutorClosure(State* L) {
  g_api->checkany(L, 1);
  bool result = false;
  if (g_env && g_api->type(L, 1) == kTypeFunction) {
    const void* pointer = g_api->topointer(L, 1);
    result = g_env->isExecutorClosure(pointer);
  }
  g_api->pushboolean(L, result ? 1 : 0);
  return 1;
}

int u1GetRawMetatable(State* L) {
  g_api->checkany(L, 1);
  if (g_api->getmetatable(L, 1)) return 1;
  g_api->pushnil(L);
  return 1;
}

int u1SetRawMetatable(State* L) {
  const int metatableType = g_api->type(L, 2);
  if (metatableType != kTypeTable && metatableType != kTypeNil) {
    return raise(L, "setrawmetatable: metatable must be a table or nil");
  }
  // lua_setmetatable refuses readonly tables; lift the lock around the call.
  int wasReadonly = 0;
  if (g_api->type(L, 1) == kTypeTable) {
    wasReadonly = g_api->getreadonly(L, 1);
    if (wasReadonly) g_api->setreadonly(L, 1, 0);
  }
  const int ok = g_api->setmetatable(L, 1);
  if (wasReadonly) g_api->setreadonly(L, 1, 1);
  g_api->pushboolean(L, ok ? 1 : 0);
  return 1;
}

int u1IsReadonly(State* L) {
  g_api->checktype(L, 1, kTypeTable);
  g_api->pushboolean(L, g_api->getreadonly(L, 1) ? 1 : 0);
  return 1;
}

int u1SetReadonly(State* L) {
  g_api->checktype(L, 1, kTypeTable);
  int enabled = 1;
  if (g_api->type(L, 2) != kTypeNil) {
    g_api->checktype(L, 2, kTypeBoolean);
    enabled = g_api->toboolean(L, 2);
  }
  g_api->setreadonly(L, 1, enabled);
  return 0;
}

int u1MakeWriteable(State* L) {
  g_api->checktype(L, 1, kTypeTable);
  g_api->setreadonly(L, 1, 0);
  return 0;
}

SandboxFilesystem* requireFilesystem(State* L, const char* name) {
  if (g_env && g_env->filesystem() && g_env->filesystem()->hasWorkspace()) {
    return g_env->filesystem();
  }
  raise(L, std::string(name) + ": workspace is not configured");
  return nullptr;
}

int u1ReadFile(State* L) {
  size_t length = 0;
  const char* path = g_api->checklstring(L, 1, &length);
  SandboxFilesystem* filesystem = requireFilesystem(L, "readfile");
  if (!filesystem) return 0;
  auto result = filesystem->readFile(std::string_view(path ? path : "", length));
  if (!result) return raise(L, "readfile: " + result.error().message);
  g_api->pushlstring(L, result.value().data(), result.value().size());
  return 1;
}

int writeFileBinding(State* L, bool append) {
  const char* name = append ? "appendfile" : "writefile";
  size_t pathLength = 0;
  size_t dataLength = 0;
  const char* path = g_api->checklstring(L, 1, &pathLength);
  const char* data = g_api->checklstring(L, 2, &dataLength);
  SandboxFilesystem* filesystem = requireFilesystem(L, name);
  if (!filesystem) return 0;
  auto status = filesystem->writeFile(std::string_view(path ? path : "", pathLength),
                                      std::string_view(data ? data : "", dataLength), append);
  if (!status) return raise(L, std::string(name) + ": " + status.error().message);
  return 0;
}

int u1WriteFile(State* L) { return writeFileBinding(L, false); }

int u1AppendFile(State* L) { return writeFileBinding(L, true); }

int u1ListFiles(State* L) {
  size_t length = 0;
  const char* path = g_api->optlstring(L, 1, "", &length);
  SandboxFilesystem* filesystem = requireFilesystem(L, "listfiles");
  if (!filesystem) return 0;
  auto entries = filesystem->list(std::string_view(path ? path : "", length));
  if (!entries) {
    if (entries.error().code != kNotFound) {
      return raise(L, "listfiles: " + entries.error().message);
    }
    g_api->createtable(L, 0, 0);
    return 1;
  }
  const std::vector<std::string>& names = entries.value();
  g_api->createtable(L, static_cast<int>(names.size()), 0);
  for (size_t i = 0; i < names.size(); ++i) {
    g_api->pushlstring(L, names[i].data(), names[i].size());
    g_api->rawseti(L, -2, static_cast<int>(i + 1));
  }
  return 1;
}

int u1IsFile(State* L) {
  size_t length = 0;
  const char* path = g_api->checklstring(L, 1, &length);
  SandboxFilesystem* filesystem = requireFilesystem(L, "isfile");
  if (!filesystem) return 0;
  const std::string_view relative(path ? path : "", length);
  bool isFile = false;
  auto exists = filesystem->exists(relative);
  if (exists && *exists) {
    auto folder = filesystem->isFolder(relative);
    isFile = folder && !*folder;
  }
  g_api->pushboolean(L, isFile ? 1 : 0);
  return 1;
}

int u1IsFolder(State* L) {
  size_t length = 0;
  const char* path = g_api->checklstring(L, 1, &length);
  SandboxFilesystem* filesystem = requireFilesystem(L, "isfolder");
  if (!filesystem) return 0;
  auto folder = filesystem->isFolder(std::string_view(path ? path : "", length));
  g_api->pushboolean(L, folder && *folder ? 1 : 0);
  return 1;
}

int u1DelFile(State* L) {
  size_t length = 0;
  const char* path = g_api->checklstring(L, 1, &length);
  SandboxFilesystem* filesystem = requireFilesystem(L, "delfile");
  if (!filesystem) return 0;
  auto status = filesystem->deleteFile(std::string_view(path ? path : "", length));
  if (!status) return raise(L, "delfile: " + status.error().message);
  return 0;
}

int u1DelFolder(State* L) {
  size_t length = 0;
  const char* path = g_api->checklstring(L, 1, &length);
  SandboxFilesystem* filesystem = requireFilesystem(L, "delfolder");
  if (!filesystem) return 0;
  auto status = filesystem->deleteFolder(std::string_view(path ? path : "", length));
  if (!status) return raise(L, "delfolder: " + status.error().message);
  return 0;
}

int u1MakeFolder(State* L) {
  size_t length = 0;
  const char* path = g_api->checklstring(L, 1, &length);
  SandboxFilesystem* filesystem = requireFilesystem(L, "makefolder");
  if (!filesystem) return 0;
  auto status = filesystem->makeFolder(std::string_view(path ? path : "", length));
  if (!status) return raise(L, "makefolder: " + status.error().message);
  return 0;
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

bool hasClosureApi(const LuauVm::Api& api) { return api.tocfunction && api.type; }

bool hasExecutorClosureApi(const LuauVm::Api& api) {
  return api.topointer && api.type && api.pushboolean;
}

bool hasMetatableApi(const LuauVm::Api& api) { return api.getmetatable && api.pushnil; }

bool hasSetRawMetatableApi(const LuauVm::Api& api) {
  return api.setmetatable && api.type && api.getreadonly && api.setreadonly && api.pushboolean;
}

bool hasReadonlyApi(const LuauVm::Api& api) {
  return api.getreadonly && api.type && api.pushboolean;
}

bool hasSetReadonlyApi(const LuauVm::Api& api) {
  return api.setreadonly && api.checktype && api.toboolean && api.type;
}

bool hasFilesystemApi(const LuauVm::Api& api) {
  return api.pushlstring && api.checklstring && api.optlstring && api.createtable &&
         api.rawseti && api.pushboolean && api.error;
}

void createGlobalEnvironment(const LuauVm::Api& api, State* L, bool* ready) {
  if (!api.createtable || !api.setmetatable || !api.setfield || !api.getfield || !api.pushvalue ||
      !api.gettop || !api.settop) {
    *ready = false;
    return;
  }
  const int top = api.gettop(L);
  api.createtable(L, 0, 0);                  // [env]
  api.createtable(L, 0, 1);                  // [env, mt]
  api.pushvalue(L, kGlobalsIndex);           // [env, mt, globals]
  api.setfield(L, -2, "__index");            // [env, mt]
  api.setmetatable(L, -2);                   // [env]
  api.pushvalue(L, -1);                      // [env, env]
  api.setfield(L, kGlobalsIndex, kGenvKey);  // [env]
  api.settop(L, top);
  *ready = true;
}

}  // namespace

LuauEnvironment::LuauEnvironment(LuauVm::Api api) : api_(api) {}

LuauEnvironment::~LuauEnvironment() {
  if (g_env == this) g_env = nullptr;
  if (g_api == &api_) g_api = nullptr;
}

const char* const* LuauEnvironment::globalNames() {
  static const char* names[] = {
      "unitedone_version", "unitedone_echo",   "unitedone_add",
      "unitedone_enabled", "unitedone_typeof", "getgenv",
      "getrenv",           "loadstring",       "checkcaller",
      "iscclosure",        "islclosure",       "isexecutorclosure",
      "getrawmetatable",   "setrawmetatable",  "isreadonly",
      "setreadonly",       "makewriteable",    "readfile",
      "writefile",         "appendfile",       "listfiles",
      "isfile",            "isfolder",         "delfile",
      "delfolder",         "makefolder",       nullptr,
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
  createGlobalEnvironment(api_, L, &globalEnvReady_);
  for (const GlobalBinding& binding : kBindings) {
    registerGlobal(L, binding.function, binding.name);
  }
  if (hasLoadStringApi(api_)) registerGlobal(L, u1LoadString, "loadstring");
  registerGlobal(L, u1CheckCaller, "checkcaller");
  if (hasClosureApi(api_)) {
    registerGlobal(L, u1IsCClosure, "iscclosure");
    registerGlobal(L, u1IsLClosure, "islclosure");
  }
  if (hasExecutorClosureApi(api_)) registerGlobal(L, u1IsExecutorClosure, "isexecutorclosure");
  if (hasMetatableApi(api_)) registerGlobal(L, u1GetRawMetatable, "getrawmetatable");
  if (hasSetRawMetatableApi(api_)) registerGlobal(L, u1SetRawMetatable, "setrawmetatable");
  if (hasReadonlyApi(api_)) registerGlobal(L, u1IsReadonly, "isreadonly");
  if (hasSetReadonlyApi(api_)) {
    registerGlobal(L, u1SetReadonly, "setreadonly");
    registerGlobal(L, u1MakeWriteable, "makewriteable");
  }
  if (hasFilesystemApi(api_)) {
    registerGlobal(L, u1ReadFile, "readfile");
    registerGlobal(L, u1WriteFile, "writefile");
    registerGlobal(L, u1AppendFile, "appendfile");
    registerGlobal(L, u1ListFiles, "listfiles");
    registerGlobal(L, u1IsFile, "isfile");
    registerGlobal(L, u1IsFolder, "isfolder");
    registerGlobal(L, u1DelFile, "delfile");
    registerGlobal(L, u1DelFolder, "delfolder");
    registerGlobal(L, u1MakeFolder, "makefolder");
  }
  installedState_ = globalState;
  return true;
}

bool LuauEnvironment::applyGlobalEnvironment(void* thread) {
  if (!globalEnvReady_ || !thread || !api_.getfield || !api_.setfenv) return false;
  State* L = static_cast<State*>(thread);
  api_.getfield(L, kGlobalsIndex, kGenvKey);
  return api_.setfenv(L, -2) != 0;
}

}  // namespace unitedone::executor
