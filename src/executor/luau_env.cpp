#include "unitedone/executor/luau_env.hpp"

#include <cctype>
#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>

#include "unitedone/luau_compiler.hpp"

namespace unitedone::executor {

namespace {

using State = LuauVm::State;

// Luau pseudo-indices (luaconf.h: LUAI_MAXCSTACK = 8000).
constexpr int kGlobalsIndex = -10002;
constexpr int kUpvalue1 = kGlobalsIndex - 1;  // lua_upvalueindex(1)
constexpr int kUpvalue2 = kGlobalsIndex - 2;  // lua_upvalueindex(2)

// Lua type tags (lua.h).
constexpr int kTypeNone = -1;  // LUA_TNONE: argument not present
constexpr int kTypeNil = 0;
constexpr int kTypeBoolean = 1;
constexpr int kTypeString = 5;
constexpr int kTypeTable = 6;
constexpr int kTypeFunction = 7;

// TValue tags (same numbering as lua_type for the values constants can hold).
constexpr uint32_t kTagNil = 0;
constexpr uint32_t kTagBoolean = 1;
constexpr uint32_t kTagNumber = 3;
constexpr uint32_t kTagString = 5;
constexpr uint32_t kTagFunction = 7;
constexpr uint32_t kTagUpvalue = 0xf;

// Key holding the executor environment table (getgenv) in the game globals.
constexpr const char* kGenvKey = "__unitedone_genv";

// Roblox grants unsandboxed script threads every capability bit except the
// identity bits (2.751.1608 thread setup: `orr x8, x0, #0x3fffffffffff00`).
// The identity contributes its capability table entry (low byte and high
// bits) through lua_getidentitycapabilities.
constexpr uint64_t kScriptCapabilities = 0x3fffffffffff00ULL;

// Capability mask referenced by Proto.userdata: all ones keeps every
// capability the thread identity grants.
uint64_t g_unrestrictedCapabilities = ~uint64_t{0};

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

// Binds `alias` to the same closure as `name` so `alias == name` holds.
void aliasGlobal(State* L, const char* name, const char* alias) {
  g_api->getfield(L, kGlobalsIndex, name);
  g_api->setfield(L, kGlobalsIndex, alias);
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

  // Baseline optimization with full debug info (line numbers and names) so
  // debug.info / getupvalue behave like Roblox-compiled scripts.
  LuauCompileResult compiled = compileLuauSource(source, 1, 2);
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
      if (g_api->topointer) {
        void* closure = const_cast<void*>(g_api->topointer(L, -1));
        g_env->registerClosure(closure);
        g_env->grantProtoCapabilities(closure);
      }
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

// Forwards a call to the closure stored in upvalue 1 (the original function),
// preserving yields and multiple results.
int forwardCall(State* L) {
  const int nargs = g_api->gettop(L);
  g_api->pushvalue(L, kUpvalue1);
  g_api->insert(L, 1);
  return g_api->callyieldable(L, nargs, -1);
}

int u1ForwardThunk(State* L) { return forwardCall(L); }

int u1CoroutineShim(State* L) {
  if (g_env) g_env->registerThread(L);
  return forwardCall(L);
}

int u1ForwardCont(State* L, int status) {
  (void)status;
  return g_api->gettop(L);
}

int u1CoroutineWrapper(State* L) {
  g_api->checktype(L, 1, kTypeFunction);
  g_api->pushvalue(L, 1);
  g_api->pushcclosurek(L, u1CoroutineShim, "coroutine", 1, u1ForwardCont);
  g_api->replace(L, 1);
  g_api->pushvalue(L, kUpvalue1);
  g_api->insert(L, 1);
  g_api->call(L, 1, 1);
  return 1;
}

// coroutine.resume: switches to the resumed coroutine's thread context so it
// runs with its own identity/capabilities (setthreadidentity inside it takes
// effect) and restores the caller's context afterwards.
int u1CoroutineResume(State* L) {
  const int nargs = g_api->gettop(L);
  State* co = nullptr;
  if (nargs >= 1 && g_api->tothread) co = static_cast<State*>(g_api->tothread(L, 1));
  alignas(16) unsigned char snapshot[0x40] = {};
  bool entered = false;
  if (co && g_env) entered = g_env->enterThreadContext(co, snapshot);
  g_api->pushvalue(L, kUpvalue1);
  g_api->insert(L, 1);
  g_api->call(L, nargs, -1);
  if (entered) g_env->leaveThreadContext(snapshot);
  return g_api->gettop(L);
}

// The function returned by coroutine.wrap: resumes the coroutine through the
// wrapped coroutine.resume (context switch included) and re-raises errors the
// way Roblox's wrap does (caller position prefix for string errors).
int u1CoroutineWrapInvoke(State* L) {
  const int nargs = g_api->gettop(L);
  g_api->pushvalue(L, kUpvalue2);  // wrapped coroutine.resume
  g_api->insert(L, 1);
  g_api->pushvalue(L, kUpvalue1);  // coroutine thread
  g_api->insert(L, 2);
  g_api->call(L, nargs + 1, -1);
  if (g_api->type(L, 1) == kTypeBoolean && g_api->toboolean(L, 1) == 0) {
    if (g_api->type(L, 2) == kTypeString) {
      std::string message;
      if (g_api->where) {
        g_api->where(L, 1);
        size_t length = 0;
        const char* text = g_api->tostring(L, -1, &length);
        if (text) message.assign(text, length);
        g_api->remove(L, -1);
      }
      size_t length = 0;
      const char* text = g_api->tostring(L, 2, &length);
      if (text) message.append(text, length);
      g_api->pushlstring(L, message.data(), message.size());
      return g_api->error(L);
    }
    g_api->pushvalue(L, 2);
    return g_api->error(L);
  }
  g_api->remove(L, 1);
  return g_api->gettop(L);
}

// coroutine.wrap: upvalue 1 is the wrapped coroutine.create and upvalue 2 the
// wrapped coroutine.resume; creates the coroutine and returns the invoker.
int u1CoroutineWrap(State* L) {
  g_api->checktype(L, 1, kTypeFunction);
  g_api->pushvalue(L, kUpvalue1);
  g_api->insert(L, 1);
  g_api->call(L, 1, 1);
  g_api->settop(L, 1);
  g_api->pushvalue(L, -1);
  g_api->pushvalue(L, kUpvalue2);
  g_api->pushcclosurek(L, u1CoroutineWrapInvoke, "wrap", 2, nullptr);
  if (g_api->topointer && g_env) g_env->registerClosure(g_api->topointer(L, -1));
  g_api->remove(L, -2);
  return 1;
}

int wrapTaskFunction(State* L, int argumentIndex) {
  if (g_api->type(L, argumentIndex) == kTypeFunction) {
    g_api->pushvalue(L, argumentIndex);
    g_api->pushcclosurek(L, u1CoroutineShim, "task", 1, u1ForwardCont);
    g_api->replace(L, argumentIndex);
  }
  const int nargs = g_api->gettop(L);
  g_api->pushvalue(L, kUpvalue1);
  g_api->insert(L, 1);
  return g_api->callyieldable(L, nargs, -1);
}

int u1TaskSpawn(State* L) { return wrapTaskFunction(L, 1); }

int u1TaskDelay(State* L) { return wrapTaskFunction(L, 2); }

int u1NewCClosure(State* L) {
  g_api->checktype(L, 1, kTypeFunction);
  g_api->pushvalue(L, 1);
  g_api->pushcclosurek(L, u1ForwardThunk, "newcclosure", 1, u1ForwardCont);
  if (g_api->topointer && g_env) g_env->registerClosure(g_api->topointer(L, -1));
  return 1;
}

int u1CloneFunction(State* L) {
  g_api->checktype(L, 1, kTypeFunction);
  const bool wasExecutor =
      g_env && g_api->topointer && g_env->isExecutorClosure(g_api->topointer(L, 1));
  if (g_api->tocfunction(L, 1) == nullptr) {
    g_api->clonefunction(L, 1);
  } else {
    // Upstream lua_clonefunction only clones Lua closures; C closures get a
    // fresh yieldable wrapper with the same behaviour.
    g_api->pushvalue(L, 1);
    g_api->pushcclosurek(L, u1ForwardThunk, "clonefunction", 1, u1ForwardCont);
  }
  if (wasExecutor && g_api->topointer && g_env) g_env->registerClosure(g_api->topointer(L, -1));
  return 1;
}

// Compiles and loads the script at `path` (relative to the workspace) as a
// function on top of the stack. Returns 0 on success, non-zero with the error
// message in *errorOut on failure.
int loadFileChunk(State* L, const std::string& path, std::string* errorOut) {
  SandboxFilesystem* filesystem = g_env ? g_env->filesystem() : nullptr;
  if (!filesystem || !filesystem->hasWorkspace()) {
    *errorOut = "loadfile: workspace is not configured";
    return 1;
  }
  auto file = filesystem->readFile(path);
  if (!file) {
    *errorOut = "loadfile: " + file.error().message;
    return 1;
  }
  LuauCompileResult compiled = compileLuauSource(file.value(), 1, 2);
  if (!compiled.ok) {
    *errorOut = compiled.error;
    return 1;
  }
  std::string chunk = std::move(compiled.bytecode);
  if (g_env->opcodeMap() && g_env->opcodeMap()->valid()) {
    if (auto encoded = encodeBytecodeForBuild(chunk, *g_env->opcodeMap())) {
      chunk = std::move(*encoded);
    }
  }
  const std::string chunkName = "@" + path;
  const int status = g_api->load(L, chunkName.c_str(), chunk.data(), chunk.size(), 0);
  if (status != 0) {
    size_t length = 0;
    const char* text = g_api->tolstring(L, -1, &length);
    *errorOut = text ? std::string(text, length) : std::string("loadfile failed");
    g_api->settop(L, -3);
    return 1;
  }
  if (g_api->topointer && g_env) {
    void* closure = const_cast<void*>(g_api->topointer(L, -1));
    g_env->registerClosure(closure);
    g_env->grantProtoCapabilities(closure);
  }
  g_env->applyGlobalEnvironment(L);
  return 0;
}

int u1LoadFile(State* L) {
  size_t length = 0;
  const char* path = g_api->checklstring(L, 1, &length);
  std::string error;
  if (loadFileChunk(L, std::string(path ? path : "", length), &error) != 0) {
    g_api->pushnil(L);
    g_api->pushlstring(L, error.data(), error.size());
    return 2;
  }
  return 1;
}

int u1DoFile(State* L) {
  size_t length = 0;
  const char* path = g_api->checklstring(L, 1, &length);
  std::string error;
  if (loadFileChunk(L, std::string(path ? path : "", length), &error) != 0) {
    return raise(L, error);
  }
  // Move the chunk to slot 1 and drop the path argument so its results land at
  // the base of the frame.
  g_api->pushvalue(L, -1);
  g_api->replace(L, 1);
  g_api->settop(L, 1);
  g_api->call(L, 0, -1);
  return g_api->gettop(L);
}

int u1SetClipboard(State* L) {
  size_t length = 0;
  const char* text = g_api->checklstring(L, 1, &length);
  if (!g_env || !g_env->platform().writeClipboard) {
    return raise(L, "setclipboard: clipboard is not available on this platform");
  }
  if (!g_env->platform().writeClipboard(std::string_view(text ? text : "", length))) {
    return raise(L, "setclipboard: failed to write to the clipboard");
  }
  return 0;
}

int u1GetClipboard(State* L) {
  if (!g_env || !g_env->platform().readClipboard) {
    return raise(L, "getclipboard: clipboard is not available on this platform");
  }
  const std::string text = g_env->platform().readClipboard();
  g_api->pushlstring(L, text.data(), text.size());
  return 1;
}

int u1IsActive(State* L) {
  const bool active = g_env && g_env->platform().isActive && g_env->platform().isActive();
  g_api->pushboolean(L, active ? 1 : 0);
  return 1;
}

int u1IdentifyExecutor(State* L) {
  g_api->pushstring(L, "UnitedOne");
  g_api->pushstring(L, "1.0");
  return 2;
}

int u1GetExecutorName(State* L) {
  g_api->pushstring(L, "UnitedOne");
  return 1;
}

int u1GetUpvalue(State* L) {
  g_api->checktype(L, 1, kTypeFunction);
  const int index = g_api->checkinteger(L, 2);
  const char* name = g_api->getupvalue(L, 1, index);
  if (!name) {
    g_api->pushnil(L);
    return 1;
  }
  g_api->pushstring(L, name);
  g_api->insert(L, -2);
  return 2;
}

int u1SetUpvalue(State* L) {
  g_api->checktype(L, 1, kTypeFunction);
  const int index = g_api->checkinteger(L, 2);
  g_api->checkany(L, 3);
  g_api->pushvalue(L, 3);
  const char* name = g_api->setupvalue(L, 1, index);
  if (!name) {
    g_api->pushnil(L);
    return 1;
  }
  g_api->pushstring(L, name);
  return 1;
}

int u1GetUpvalues(State* L) {
  g_api->checktype(L, 1, kTypeFunction);
  g_api->createtable(L, 0, 0);
  for (int i = 1;; ++i) {
    const char* name = g_api->getupvalue(L, 1, i);
    if (!name) break;
    g_api->rawseti(L, -2, i);
  }
  return 1;
}

template <typename T>
T readField(const void* base, uint64_t offset) {
  T value{};
  if (base) std::memcpy(&value, static_cast<const char*>(base) + offset, sizeof(T));
  return value;
}

template <typename T>
void writeField(void* base, uint64_t offset, const T& value) {
  if (base) std::memcpy(static_cast<char*>(base) + offset, &value, sizeof(T));
}

const LuauVm::Layout& layout() {
  static const LuauVm::Layout fallback{};
  return g_env ? g_env->layout() : fallback;
}

// Reads the identity stored in the thread data object of L (0 when the thread
// has no thread data, e.g. the main state before Roblox's userthread hook).
int readThreadIdentity(State* L) {
  const LuauVm::Layout& l = layout();
  void* data = readField<void*>(L, l.stateThreadData);
  if (!data) return 0;
  return readField<int32_t>(data, l.threadDataIdentity);
}

// Writes `identity` into the thread data of L and recomputes the capability
// mask the way Roblox does for an unsandboxed script thread: the identity's
// capability table entry (low byte and high identity bits) plus the sandbox
// capability bits. When the calling OS thread's security context currently
// belongs to L, the context is re-applied so Roblox's capability checks see
// the change at once.
bool writeThreadIdentity(State* L, int identity) {
  const LuauVm::Layout& l = layout();
  void* data = readField<void*>(L, l.stateThreadData);
  if (!data) return false;
  uint64_t capabilities = readField<uint64_t>(data, l.threadDataCapabilities);
  if (g_api->identityCapabilities) {
    int32_t value = identity;
    capabilities = static_cast<uint64_t>(g_api->identityCapabilities(&value)) |
                   (capabilities & kScriptCapabilities);
  }
  writeField<int32_t>(data, l.threadDataIdentity, identity);
  writeField<uint64_t>(data, l.threadDataCapabilities, capabilities);
  if (g_api->currentThreadContext && g_api->enterThreadContext) {
    void* context = g_api->currentThreadContext();
    if (context && readField<void*>(context, l.threadContextState) == L) {
      alignas(16) unsigned char snapshot[0x40] = {};
      g_api->enterThreadContext(snapshot, L);
    }
  }
  return true;
}

int u1GetThreadIdentity(State* L) {
  g_api->pushinteger(L, readThreadIdentity(L));
  return 1;
}

int u1SetThreadIdentity(State* L) {
  const int identity = g_api->checkinteger(L, 1);
  writeThreadIdentity(L, identity);
  return 0;
}

// Resolves the Proto* backing the Luau closure at stack index `index`.
// Raises for non-functions and C closures (which have no prototype).
void* protoOfFunction(State* L, int index, const char* name, void** closureOut) {
  const LuauVm::Layout& l = layout();
  if (g_api->type(L, index) != kTypeFunction) {
    raise(L, std::string(name) + ": expected function");
    return nullptr;
  }
  void* closure = const_cast<void*>(g_api->topointer(L, index));
  if (!closure) {
    raise(L, std::string(name) + ": function has no closure object");
    return nullptr;
  }
  if (readField<uint8_t>(closure, l.closureIsC) != 0) {
    raise(L, std::string(name) + ": C closures are not supported");
    return nullptr;
  }
  void* proto = readField<void*>(closure, l.closureProto);
  if (!proto) {
    raise(L, std::string(name) + ": function has no prototype");
    return nullptr;
  }
  if (closureOut) *closureOut = closure;
  return proto;
}

// Copies the 16-byte TValue at `slot` onto the top of L's stack (used for
// constants that have no push API equivalent: resolved imports/functions,
// tables, vectors).
void pushRawTValue(State* L, const void* slot) {
  const LuauVm::Layout& l = layout();
  g_api->checkstack(L, 1);
  char* top = readField<char*>(L, l.stateTop);
  std::memcpy(top, slot, l.tvalueSize);
  writeField<char*>(L, l.stateTop, top + l.tvalueSize);
}

// Pushes the constant stored in the 16-byte TValue at `slot`.
void pushConstant(State* L, const void* slot) {
  const LuauVm::Layout& l = layout();
  const uint32_t tag = readField<uint32_t>(slot, l.tvalueTag);
  switch (tag) {
    case kTagNil:
      g_api->pushnil(L);
      break;
    case kTagBoolean:
      g_api->pushboolean(L, readField<uint32_t>(slot, 0) != 0 ? 1 : 0);
      break;
    case kTagNumber:
      g_api->pushnumber(L, readField<double>(slot, 0));
      break;
    case kTagString: {
      const void* text = readField<const void*>(slot, 0);
      if (!text) {
        g_api->pushnil(L);
        break;
      }
      const char* data = static_cast<const char*>(text) + l.tstringData;
      const uint32_t length = readField<uint32_t>(text, l.tstringLength);
      g_api->pushlstring(L, data, length);
      break;
    }
    default:
      // Functions (e.g. GETIMPORT constants resolved at load time), tables
      // and vectors are pushed as their raw TValue.
      pushRawTValue(L, slot);
      break;
  }
}

// Creates a fresh Lua closure for `proto` with the env of `parentClosure` and
// pushes it onto `L`'s stack. Upvalues are initialized to closed nil upvalues
// so the closure is safe to call (the real captured values of active closures
// are not reproduced).
bool pushProtoClosure(State* L, void* parentClosure, void* proto) {
  const LuauVm::Layout& l = layout();
  if (!proto || !g_api->newlclosure) return false;
  const int nups = readField<uint8_t>(proto, l.protoNups);
  void* env = readField<void*>(parentClosure, l.closureEnv);
  g_api->checkstack(L, 2);
  void* closure = g_api->newlclosure(L, nups, env, proto);
  if (!closure) return false;
  char* top = readField<char*>(L, l.stateTop);
  writeField<void*>(top, 0, closure);
  writeField<uint32_t>(top, l.tvalueTag, kTagFunction);
  top += l.tvalueSize;
  writeField<char*>(L, l.stateTop, top);
  if (nups <= 0) return true;
  // Temporary nil stack slot that the closed upvalues capture.
  writeField<uint32_t>(top, l.tvalueTag, kTagNil);
  char* slot = top;
  top += l.tvalueSize;
  writeField<char*>(L, l.stateTop, top);
  for (int i = 0; i < nups; ++i) {
    void* upvalue = g_api->findupval(L, slot);
    g_api->closeupvals(L, slot);
    if (!upvalue) break;
    char* ref = static_cast<char*>(closure) + l.closureUpvalues +
                static_cast<uint64_t>(i) * l.tvalueSize;
    writeField<void*>(ref, 0, upvalue);
    writeField<uint32_t>(ref, l.tvalueTag, kTagUpvalue);
  }
  writeField<char*>(L, l.stateTop, slot);
  return true;
}

int u1GetConstants(State* L) {
  g_api->checktype(L, 1, kTypeFunction);
  void* proto = protoOfFunction(L, 1, "debug.getconstants", nullptr);
  if (!proto) return 0;
  const LuauVm::Layout& l = layout();
  int count = readField<int32_t>(proto, l.protoConstantCount);
  const void* constants = readField<const void*>(proto, l.protoConstants);
  if (count < 0 || !constants) count = 0;
  g_api->createtable(L, count, 0);
  for (int i = 0; i < count; ++i) {
    const void* slot = static_cast<const char*>(constants) +
                       static_cast<uint64_t>(i) * l.tvalueSize;
    pushConstant(L, slot);
    g_api->rawseti(L, -2, i + 1);
  }
  return 1;
}

int u1GetConstant(State* L) {
  g_api->checktype(L, 1, kTypeFunction);
  const int index = g_api->checkinteger(L, 2);
  void* proto = protoOfFunction(L, 1, "debug.getconstant", nullptr);
  if (!proto) return 0;
  const LuauVm::Layout& l = layout();
  const int count = readField<int32_t>(proto, l.protoConstantCount);
  const void* constants = readField<const void*>(proto, l.protoConstants);
  if (index < 1 || index > count || !constants) {
    g_api->pushnil(L);
    return 1;
  }
  const void* slot = static_cast<const char*>(constants) +
                     static_cast<uint64_t>(index - 1) * l.tvalueSize;
  pushConstant(L, slot);
  return 1;
}

int u1SetConstant(State* L) {
  g_api->checktype(L, 1, kTypeFunction);
  const int index = g_api->checkinteger(L, 2);
  g_api->checkany(L, 3);
  void* proto = protoOfFunction(L, 1, "debug.setconstant", nullptr);
  if (!proto) return 0;
  const LuauVm::Layout& l = layout();
  const int count = readField<int32_t>(proto, l.protoConstantCount);
  void* constants = readField<void*>(proto, l.protoConstants);
  if (index < 1 || index > count || !constants) {
    return raise(L, "debug.setconstant: constant index out of range");
  }
  void* slot = static_cast<char*>(constants) +
               static_cast<uint64_t>(index - 1) * l.tvalueSize;
  const char* base = readField<const char*>(L, l.stateBase);
  if (!base) return raise(L, "debug.setconstant: stack base unavailable");
  // Argument 3's raw TValue (base is the frame's first argument slot).
  const void* value = base + 2 * l.tvalueSize;
  std::memcpy(slot, value, l.tvalueSize);
  const uint32_t tag = readField<uint32_t>(slot, l.tvalueTag);
  if (tag >= kTagString) {
    void* object = readField<void*>(slot, 0);
    if (object && g_api->barrier) g_api->barrier(L, proto, object);
  }
  return 0;
}

int u1GetProtos(State* L) {
  g_api->checktype(L, 1, kTypeFunction);
  void* closure = nullptr;
  void* proto = protoOfFunction(L, 1, "debug.getprotos", &closure);
  if (!proto) return 0;
  const LuauVm::Layout& l = layout();
  int count = readField<int32_t>(proto, l.protoProtoCount);
  const void* protos = readField<const void*>(proto, l.protoProtos);
  if (count < 0 || !protos) count = 0;
  g_api->createtable(L, count, 0);
  for (int i = 0; i < count; ++i) {
    void* child = readField<void*>(static_cast<const char*>(protos) +
                                       static_cast<uint64_t>(i) * sizeof(void*),
                                   0);
    if (!pushProtoClosure(L, closure, child)) g_api->pushnil(L);
    g_api->rawseti(L, -2, i + 1);
  }
  return 1;
}

int u1GetProto(State* L) {
  g_api->checktype(L, 1, kTypeFunction);
  const int index = g_api->checkinteger(L, 2);
  bool activated = false;
  const int activatedType = g_api->type(L, 3);
  if (activatedType != kTypeNil && activatedType != kTypeNone) {
    g_api->checktype(L, 3, kTypeBoolean);
    activated = g_api->toboolean(L, 3) != 0;
  }
  void* closure = nullptr;
  void* proto = protoOfFunction(L, 1, "debug.getproto", &closure);
  if (!proto) return 0;
  const LuauVm::Layout& l = layout();
  const int count = readField<int32_t>(proto, l.protoProtoCount);
  const void* protos = readField<const void*>(proto, l.protoProtos);
  if (index < 1 || index > count || !protos) {
    return raise(L, "debug.getproto: proto index out of range");
  }
  void* child = readField<void*>(static_cast<const char*>(protos) +
                                     static_cast<uint64_t>(index - 1) * sizeof(void*),
                                 0);
  if (!activated) {
    if (!pushProtoClosure(L, closure, child)) {
      g_api->pushnil(L);
    }
    return 1;
  }
  g_api->createtable(L, 1, 0);
  if (!pushProtoClosure(L, closure, child)) g_api->pushnil(L);
  g_api->rawseti(L, -2, 1);
  return 1;
}

int u1Request(State* L) {
  g_api->checktype(L, 1, kTypeTable);
  if (!g_env || !g_env->platform().httpRequest) {
    return raise(L, "request: HTTP is not available on this platform");
  }
  HttpRequest request;
  g_api->getfield(L, 1, "Url");
  if (g_api->type(L, -1) != kTypeString) {
    g_api->settop(L, -2);
    return raise(L, "request: Url must be a string");
  }
  {
    size_t length = 0;
    const char* url = g_api->tostring(L, -1, &length);
    request.url.assign(url ? url : "", length);
  }
  g_api->settop(L, -2);
  g_api->getfield(L, 1, "Method");
  if (g_api->type(L, -1) == kTypeString) {
    size_t length = 0;
    const char* method = g_api->tostring(L, -1, &length);
    request.method.assign(method ? method : "", length);
    for (char& c : request.method) {
      c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
  }
  g_api->settop(L, -2);
  if (request.method.empty()) request.method = "GET";
  g_api->getfield(L, 1, "Body");
  if (g_api->type(L, -1) == kTypeString) {
    size_t length = 0;
    const char* body = g_api->tostring(L, -1, &length);
    request.body.assign(body ? body : "", length);
  }
  g_api->settop(L, -2);
  g_api->getfield(L, 1, "Headers");
  if (g_api->type(L, -1) == kTypeTable) {
    g_api->pushnil(L);
    while (g_api->next(L, -2)) {
      if (g_api->type(L, -2) == kTypeString && g_api->type(L, -1) == kTypeString) {
        size_t keyLength = 0;
        size_t valueLength = 0;
        const char* key = g_api->tostring(L, -2, &keyLength);
        const char* value = g_api->tostring(L, -1, &valueLength);
        request.headers.emplace_back(std::string(key ? key : "", keyLength),
                                     std::string(value ? value : "", valueLength));
      }
      g_api->settop(L, -2);
    }
  }
  g_api->settop(L, -2);
  HttpResponse response;
  std::string error;
  if (!g_env->platform().httpRequest(request, response, error)) {
    return raise(L, "request: " + (error.empty() ? std::string("request failed") : error));
  }
  g_api->createtable(L, 0, 4);
  g_api->pushboolean(L, response.status >= 200 && response.status < 300 ? 1 : 0);
  g_api->setfield(L, -2, "Success");
  g_api->pushinteger(L, response.status);
  g_api->setfield(L, -2, "StatusCode");
  g_api->pushlstring(L, response.body.data(), response.body.size());
  g_api->setfield(L, -2, "Body");
  g_api->createtable(L, 0, 0);
  for (const auto& header : response.headers) {
    g_api->pushlstring(L, header.second.data(), header.second.size());
    g_api->setfield(L, -2, header.first.c_str());
  }
  g_api->setfield(L, -2, "Headers");
  return 1;
}

// Resolves the stack window [base, top) of the call frame at `level` (0 = the
// debug function's own C frame, 1 = its caller). C frames are rejected.
bool resolveFrame(State* L, int level, const char* name, char** baseOut, char** topOut) {
  const LuauVm::Layout& l = layout();
  char* ci = readField<char*>(L, l.stateCi);
  char* baseCi = readField<char*>(L, l.stateBaseCi);
  if (!ci || !baseCi || level < 0) {
    raise(L, std::string(name) + ": level out of range");
    return false;
  }
  char* target = ci - static_cast<uint64_t>(level) * l.callInfoSize;
  if (target < baseCi) {
    raise(L, std::string(name) + ": level out of range");
    return false;
  }
  char* func = readField<char*>(target, l.callInfoFunc);
  void* closure = func ? readField<void*>(func, 0) : nullptr;
  if (!closure || readField<uint8_t>(closure, l.closureIsC) != 0) {
    raise(L, std::string(name) + ": C closures are not supported");
    return false;
  }
  char* base = readField<char*>(target, l.callInfoBase);
  char* top = target == ci ? readField<char*>(L, l.stateTop)
                           : readField<char*>(target + l.callInfoSize, l.callInfoFunc);
  if (!base || !top || top < base) top = base;
  *baseOut = base;
  *topOut = top;
  return true;
}

int u1GetStack(State* L) {
  const int level = g_api->checkinteger(L, 1);
  const int indexType = g_api->type(L, 2);
  const bool hasIndex = indexType != kTypeNil && indexType != kTypeNone;
  int index = 0;
  if (hasIndex) index = g_api->checkinteger(L, 2);
  char* base = nullptr;
  char* top = nullptr;
  if (!resolveFrame(L, level, "debug.getstack", &base, &top)) return 0;
  const LuauVm::Layout& l = layout();
  const int count = static_cast<int>((top - base) / static_cast<int64_t>(l.tvalueSize));
  if (hasIndex) {
    if (index < 1 || index > count) {
      g_api->pushnil(L);
      return 1;
    }
    pushConstant(L, base + static_cast<uint64_t>(index - 1) * l.tvalueSize);
    return 1;
  }
  g_api->createtable(L, count, 0);
  for (int i = 0; i < count; ++i) {
    pushConstant(L, base + static_cast<uint64_t>(i) * l.tvalueSize);
    g_api->rawseti(L, -2, i + 1);
  }
  return 1;
}

int u1SetStack(State* L) {
  const int level = g_api->checkinteger(L, 1);
  const int index = g_api->checkinteger(L, 2);
  g_api->checkany(L, 3);
  char* base = nullptr;
  char* top = nullptr;
  if (!resolveFrame(L, level, "debug.setstack", &base, &top)) return 0;
  const LuauVm::Layout& l = layout();
  const int count = static_cast<int>((top - base) / static_cast<int64_t>(l.tvalueSize));
  if (index < 1 || index > count) {
    return raise(L, "debug.setstack: index out of range");
  }
  const char* frameBase = readField<const char*>(L, l.stateBase);
  if (!frameBase) return raise(L, "debug.setstack: stack base unavailable");
  char* slot = base + static_cast<uint64_t>(index - 1) * l.tvalueSize;
  std::memcpy(slot, frameBase + 2 * l.tvalueSize, l.tvalueSize);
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

bool hasCoroutineApi(const LuauVm::Api& api) {
  return api.call && api.insert && api.callyieldable && api.gettop && api.pushvalue &&
         api.pushcclosurek && api.replace && api.checktype && api.type;
}

bool hasCloneFunctionApi(const LuauVm::Api& api) {
  return api.clonefunction && api.tocfunction && api.type && api.checktype && api.pushcclosurek &&
         api.pushvalue && api.callyieldable && api.insert && api.gettop;
}

bool hasLoadFileApi(const LuauVm::Api& api) {
  return api.load && api.tolstring && api.pushnil && api.pushlstring && api.checklstring &&
         api.settop && api.call && api.gettop && api.error && api.pushvalue && api.replace;
}

bool hasClipboardApi(const LuauVm::Api& api) {
  return api.checklstring && api.pushlstring && api.pushboolean && api.error && api.getfield;
}

bool hasUpvalueApi(const LuauVm::Api& api) {
  return api.getupvalue && api.setupvalue && api.checktype && api.checkinteger && api.checkany &&
         api.pushvalue && api.pushstring && api.pushnil && api.createtable && api.rawseti &&
         api.insert;
}

bool hasProtoApi(const LuauVm::Api& api) {
  return api.topointer && api.type && api.checktype && api.checkinteger && api.checkany &&
         api.createtable && api.rawseti && api.pushnil && api.pushboolean && api.pushnumber &&
         api.pushlstring && api.checkstack && api.newlclosure && api.findupval &&
         api.closeupvals && api.barrier && api.toboolean && api.error;
}

bool hasStackApi(const LuauVm::Api& api) {
  return api.type && api.checkinteger && api.checkany && api.createtable && api.rawseti &&
         api.pushnil && api.pushboolean && api.pushnumber && api.pushlstring && api.checkstack &&
         api.error;
}

bool hasRequestApi(const LuauVm::Api& api) {
  return api.checktype && api.getfield && api.type && api.tostring && api.next && api.pushnil &&
         api.settop && api.pushboolean && api.pushinteger && api.pushlstring && api.createtable &&
         api.setfield && api.error;
}

// Replaces the wrapped coroutine.wrap with a closure that resumes through the
// wrapped coroutine.resume (which switches to the coroutine's thread context).
// Stack: [env, real, wrapped].
bool installCoroutineWrap(const LuauVm::Api& api, State* L) {
  if (!api.settop || !api.tostring || !api.toboolean || !api.error || !api.where ||
      !api.pushlstring || !api.remove || !api.checktype || !api.tothread) {
    return false;
  }
  api.getfield(L, -1, "create");
  if (api.type(L, -1) != kTypeFunction) {
    api.remove(L, -1);
    return false;
  }
  api.getfield(L, -2, "resume");
  if (api.type(L, -1) != kTypeFunction) {
    api.remove(L, -1);
    api.remove(L, -1);
    return false;
  }
  api.pushcclosurek(L, u1CoroutineWrap, "wrap", 2, nullptr);
  if (api.topointer && g_env) g_env->registerClosure(api.topointer(L, -1));
  api.setfield(L, -2, "wrap");
  return true;
}

// Wraps coroutine.create/resume/wrap and task.spawn/defer/delay in the
// executor environment so the functions they run are registered as executor
// threads (checkcaller), run in their own thread context, and yield through
// the wrapper cleanly.
bool installLibraryWrappers(const LuauVm::Api& api, State* L) {
  if (!api.createtable || !api.getfield || !api.setfield || !api.pushcclosurek || !api.type ||
      !api.remove || !api.callyieldable || !api.insert || !api.call || !api.gettop ||
      !api.pushvalue || !api.replace || !api.setmetatable) {
    return false;
  }
  // stack: [env]
  const struct {
    const char* table;
    const char* function;
    LuauVm::CFunc wrapper;
    LuauVm::Continuation continuation;
  } functions[] = {
      {"coroutine", "create", u1CoroutineWrapper, nullptr},
      {"coroutine", "resume", u1CoroutineResume, nullptr},
      {"task", "spawn", u1TaskSpawn, u1ForwardCont},
      {"task", "defer", u1TaskSpawn, u1ForwardCont},
      {"task", "delay", u1TaskDelay, u1ForwardCont},
  };
  const char* tables[] = {"coroutine", "task"};
  for (const char* tableName : tables) {
    api.getfield(L, kGlobalsIndex, tableName);  // [env, real]
    if (api.type(L, -1) != kTypeTable) {
      api.remove(L, -1);
      continue;
    }
    api.createtable(L, 0, 3);       // [env, real, wrapped]
    api.createtable(L, 0, 1);       // [env, real, wrapped, mt]
    api.pushvalue(L, -3);           // [env, real, wrapped, mt, real]
    api.setfield(L, -2, "__index"); // [env, real, wrapped, mt]
    api.setmetatable(L, -2);        // [env, real, wrapped]
    for (const auto& entry : functions) {
      if (std::strcmp(entry.table, tableName) != 0) continue;
      api.getfield(L, -2, entry.function);  // [env, real, wrapped, original]
      if (api.type(L, -1) != kTypeFunction) {
        api.remove(L, -1);
        continue;
      }
      api.pushcclosurek(L, entry.wrapper, entry.function, 1, entry.continuation);
      if (api.topointer && g_env) g_env->registerClosure(api.topointer(L, -1));
      api.setfield(L, -2, entry.function);
    }
    if (std::strcmp(tableName, "coroutine") == 0 && !installCoroutineWrap(api, L)) {
      // Fallback when the context helpers are unavailable: forward to the real
      // coroutine.wrap.
      api.getfield(L, -2, "wrap");  // [env, real, wrapped, original]
      if (api.type(L, -1) == kTypeFunction) {
        api.pushcclosurek(L, u1CoroutineWrapper, "wrap", 1, nullptr);
        if (api.topointer && g_env) g_env->registerClosure(api.topointer(L, -1));
        api.setfield(L, -2, "wrap");
      } else {
        api.remove(L, -1);
      }
    }
    api.setfield(L, -3, tableName);  // env[tableName] = wrapped
    api.remove(L, -1);               // pop real table
  }
  // debug: fall through to the real debug table and add the upvalue helpers
  // (Roblox's debug library only ships info/traceback/profile*).
  api.getfield(L, kGlobalsIndex, "debug");  // [env, real]
  if (api.type(L, -1) != kTypeTable) {
    api.remove(L, -1);
    return true;
  }
  api.createtable(L, 0, 6);       // [env, real, wrapped]
  api.createtable(L, 0, 1);       // [env, real, wrapped, mt]
  api.pushvalue(L, -3);           // [env, real, wrapped, mt, real]
  api.setfield(L, -2, "__index"); // [env, real, wrapped, mt]
  api.setmetatable(L, -2);        // [env, real, wrapped]
  api.getfield(L, -2, "info");    // [env, real, wrapped, info?]
  if (api.type(L, -1) == kTypeFunction) {
    api.setfield(L, -2, "getinfo");
  } else {
    api.remove(L, -1);
  }
  if (hasUpvalueApi(api)) {
    const struct {
      const char* name;
      LuauVm::CFunc function;
    } debugFunctions[] = {
        {"getupvalue", u1GetUpvalue},
        {"setupvalue", u1SetUpvalue},
        {"getupvalues", u1GetUpvalues},
    };
    for (const auto& entry : debugFunctions) {
      api.pushcclosurek(L, entry.function, entry.name, 0, nullptr);
      if (api.topointer && g_env) g_env->registerClosure(api.topointer(L, -1));
      api.setfield(L, -2, entry.name);
    }
  }
  if (hasProtoApi(api)) {
    const struct {
      const char* name;
      LuauVm::CFunc function;
    } debugProtoFunctions[] = {
        {"getconstants", u1GetConstants},
        {"getconstant", u1GetConstant},
        {"setconstant", u1SetConstant},
        {"getprotos", u1GetProtos},
        {"getproto", u1GetProto},
    };
    for (const auto& entry : debugProtoFunctions) {
      api.pushcclosurek(L, entry.function, entry.name, 0, nullptr);
      if (api.topointer && g_env) g_env->registerClosure(api.topointer(L, -1));
      api.setfield(L, -2, entry.name);
    }
  }
  if (hasStackApi(api)) {
    const struct {
      const char* name;
      LuauVm::CFunc function;
    } debugStackFunctions[] = {
        {"getstack", u1GetStack},
        {"setstack", u1SetStack},
    };
    for (const auto& entry : debugStackFunctions) {
      api.pushcclosurek(L, entry.function, entry.name, 0, nullptr);
      if (api.topointer && g_env) g_env->registerClosure(api.topointer(L, -1));
      api.setfield(L, -2, entry.name);
    }
  }
  api.setfield(L, -3, "debug");  // env.debug = wrapped
  api.remove(L, -1);             // pop real table
  return true;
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
  installLibraryWrappers(api, L);            // [env]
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
      "unitedone_version", "unitedone_echo",   "unitedone_add",   "unitedone_enabled",
      "unitedone_typeof",  "getgenv",           "getrenv",         "loadstring",
      "checkcaller",       "iscclosure",        "islclosure",      "isexecutorclosure",
      "getrawmetatable",   "setrawmetatable",   "isreadonly",      "setreadonly",
      "makewriteable",     "readfile",          "writefile",       "appendfile",
      "listfiles",         "isfile",            "isfolder",        "delfile",
      "delfolder",         "makefolder",        "loadfile",        "dofile",
      "newcclosure",       "clonefunction",     "setclipboard",    "getclipboard",
      "toclipboard",       "isrbxactive",       "isgameactive",    "identifyexecutor",
      "getexecutorname",   "getupvalue",        "setupvalue",      "getupvalues",
      "request",           "http_request",      "getthreadidentity", "getidentity",
      "getthreadcontext",  "get_thread_identity", "setthreadidentity", "setidentity",
      "setthreadcontext",  "set_thread_identity", nullptr,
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
  if (hasLoadFileApi(api_)) {
    registerGlobal(L, u1LoadFile, "loadfile");
    registerGlobal(L, u1DoFile, "dofile");
  }
  if (hasCoroutineApi(api_)) registerGlobal(L, u1NewCClosure, "newcclosure");
  if (hasCloneFunctionApi(api_)) registerGlobal(L, u1CloneFunction, "clonefunction");
  if (hasClipboardApi(api_)) {
    registerGlobal(L, u1SetClipboard, "setclipboard");
    registerGlobal(L, u1GetClipboard, "getclipboard");
    aliasGlobal(L, "setclipboard", "toclipboard");
    registerGlobal(L, u1IsActive, "isrbxactive");
    registerGlobal(L, u1IsActive, "isgameactive");
  }
  registerGlobal(L, u1IdentifyExecutor, "identifyexecutor");
  registerGlobal(L, u1GetExecutorName, "getexecutorname");
  if (hasUpvalueApi(api_)) {
    registerGlobal(L, u1GetUpvalue, "getupvalue");
    registerGlobal(L, u1SetUpvalue, "setupvalue");
    registerGlobal(L, u1GetUpvalues, "getupvalues");
  }
  if (hasRequestApi(api_)) {
    registerGlobal(L, u1Request, "request");
    aliasGlobal(L, "request", "http_request");
  }
  registerGlobal(L, u1GetThreadIdentity, "getthreadidentity");
  aliasGlobal(L, "getthreadidentity", "getidentity");
  aliasGlobal(L, "getthreadidentity", "getthreadcontext");
  aliasGlobal(L, "getthreadidentity", "get_thread_identity");
  registerGlobal(L, u1SetThreadIdentity, "setthreadidentity");
  aliasGlobal(L, "setthreadidentity", "setidentity");
  aliasGlobal(L, "setthreadidentity", "setthreadcontext");
  aliasGlobal(L, "setthreadidentity", "set_thread_identity");
  installedState_ = globalState;
  return true;
}

bool LuauEnvironment::applyGlobalEnvironment(void* thread) {
  if (!globalEnvReady_ || !thread || !api_.getfield || !api_.setfenv) return false;
  State* L = static_cast<State*>(thread);
  api_.getfield(L, kGlobalsIndex, kGenvKey);
  return api_.setfenv(L, -2) != 0;
}

bool LuauEnvironment::initializeThreadIdentity(void* thread, int identity) const {
  if (!thread) return false;
  State* L = static_cast<State*>(thread);
  void* data = readField<void*>(L, layout_.stateThreadData);
  if (!data) return false;
  uint64_t capabilities = kScriptCapabilities;
  if (api_.identityCapabilities) {
    int32_t value = identity;
    capabilities |= static_cast<uint64_t>(api_.identityCapabilities(&value));
  }
  writeField<int32_t>(data, layout_.threadDataIdentity, identity);
  writeField<uint64_t>(data, layout_.threadDataCapabilities, capabilities);
  return true;
}

void LuauEnvironment::applyProtoCapabilities(void* proto) const {
  if (!proto) return;
  writeField<void*>(proto, layout_.protoUserdata, &g_unrestrictedCapabilities);
  void** children = readField<void**>(proto, layout_.protoProtos);
  const int count = readField<int32_t>(proto, layout_.protoProtoCount);
  if (!children || count <= 0 || count > 4096) return;
  for (int i = 0; i < count; ++i) applyProtoCapabilities(children[i]);
}

void LuauEnvironment::grantProtoCapabilities(void* closure) const {
  if (!closure) return;
  applyProtoCapabilities(readField<void*>(closure, layout_.closureProto));
}

bool LuauEnvironment::enterThreadContext(void* thread, void* snapshot) const {
  if (!thread || !snapshot || !api_.enterThreadContext) return false;
  State* L = static_cast<State*>(thread);
  if (!readField<void*>(L, layout_.stateThreadData)) return false;
  api_.enterThreadContext(snapshot, L);
  return true;
}

void LuauEnvironment::leaveThreadContext(void* snapshot) const {
  if (snapshot && api_.leaveThreadContext) api_.leaveThreadContext(snapshot);
}

}  // namespace unitedone::executor
