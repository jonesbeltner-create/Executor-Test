#include "unitedone/executor/luau_env.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <optional>
#include <thread>

#include <cctype>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/vm_map.h>
#endif

#include "unitedone/executor/luau_crypto.hpp"
#include "unitedone/json.hpp"
#include "unitedone/platform.hpp"
#include "unitedone/self_process.hpp"

#include "unitedone/executor/luau_gc.hpp"
#include "unitedone/luau_compiler.hpp"

namespace unitedone::executor {

namespace {

using State = LuauVm::State;

// Luau pseudo-indices (luaconf.h: LUAI_MAXCSTACK = 8000).
constexpr int kGlobalsIndex = -10002;
constexpr int kUpvalue1 = kGlobalsIndex - 1;  // lua_upvalueindex(1)
constexpr int kUpvalue2 = kGlobalsIndex - 2;  // lua_upvalueindex(2)
constexpr int kUpvalue3 = kGlobalsIndex - 3;  // lua_upvalueindex(3)

// Lua type tags (lua.h).
constexpr int kTypeNone = -1;  // LUA_TNONE: argument not present
constexpr int kTypeNil = 0;
constexpr int kTypeBoolean = 1;
constexpr int kTypeNumber = 3;
constexpr int kTypeString = 5;
constexpr int kTypeTable = 6;
constexpr int kTypeFunction = 7;
constexpr int kTypeUserdata = 8;
constexpr int kTypeThread = 9;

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

const LuauVm::Api* g_api = nullptr;
LuauEnvironment* g_env = nullptr;

// Engine fastcall handler for instance property writes, captured when the
// callback-write tracking trampoline is installed. The trampoline forwards to
// it directly so ordinary property writes pay one extra call, not a Lua call.
void* g_instanceNewindexOriginalFn = nullptr;
using DirectNewindexHandler = void (*)(State*, void*, int, uint16_t*, int);

int u1HttpContinuation(State* L, int status);
bool yieldForHttp(State* L);

int raise(State* L, const std::string& message) {
  g_api->pushlstring(L, message.data(), message.size());
  return g_api->error(L);
}

void pushGcValue(State* L, void* object, uint32_t tag);
void restoreClonedEnv(State* L, void* sourceClosure);
void* mainState();
bool readInstanceClass(void* instance, std::string* out);
template <typename T>
T readField(const void* base, uint64_t offset);
const LuauVm::Layout& layout();

void registerGlobal(State* L, LuauVm::CFunc function, const char* name) {
  g_api->pushcclosurek(L, function, name, 0, nullptr);
  if (g_api->topointer && g_env) g_env->registerClosure(g_api->topointer(L, -1));
  g_api->setfield(L, kGlobalsIndex, name);
}

// Registers a global whose C closure can yield through `continuation`.
void registerYieldableGlobal(State* L, LuauVm::CFunc function, const char* name,
                             LuauVm::Continuation continuation) {
  g_api->pushcclosurek(L, function, name, 0, continuation);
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
  (void)g_api->setmetatable(L, 1);
  if (wasReadonly) g_api->setreadonly(L, 1, 1);
  g_api->pushvalue(L, 1);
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

// Runner helpers stored in the executor environment table: the runner calls
// begin() to claim the armed execution (only the first runner runs the chunk)
// and end() once the chunk returned or raised.
int u1RunnerBegin(State* L) {
  const bool claimed = g_env && g_env->claimRunner();
  if (claimed) g_env->registerThread(L);
  g_api->pushboolean(L, claimed ? 1 : 0);
  return 1;
}

int u1RunnerEnd(State* L) {
  (void)L;
  return 0;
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
    void* source = const_cast<void*>(g_api->topointer(L, 1));
    g_api->clonefunction(L, 1);
    if (source) restoreClonedEnv(L, source);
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

int u1GetFFlag(State* L) {
  size_t length = 0;
  const char* name = g_api->checklstring(L, 1, &length);
  if (!g_env || !g_env->gameHooks().getFFlag) {
    g_api->pushnil(L);
    return 1;
  }
  const auto value = g_env->gameHooks().getFFlag(std::string_view(name ? name : "", length));
  if (!value) {
    g_api->pushnil(L);
    return 1;
  }
  if (*value == "true") {
    g_api->pushboolean(L, 1);
    return 1;
  }
  if (*value == "false") {
    g_api->pushboolean(L, 0);
    return 1;
  }
  char* end = nullptr;
  const double number = std::strtod(value->c_str(), &end);
  if (!value->empty() && end && *end == '\0') {
    g_api->pushnumber(L, number);
    return 1;
  }
  g_api->pushlstring(L, value->data(), value->size());
  return 1;
}

int u1SetFFlag(State* L) {
  size_t length = 0;
  const char* name = g_api->checklstring(L, 1, &length);
  const int valueType = g_api->type(L, 2);
  std::string value;
  if (valueType == kTypeBoolean) {
    value = g_api->toboolean(L, 2) ? "true" : "false";
  } else if (valueType == kTypeNumber) {
    double number = 0.0;
    if (g_api->tonumberx) {
      int isNumber = 0;
      number = g_api->tonumberx(L, 2, &isNumber);
    } else if (g_api->checknumber) {
      number = g_api->checknumber(L, 2);
    } else {
      number = static_cast<double>(g_api->checkinteger(L, 2));
    }
    char buffer[64];
    if (number == static_cast<double>(static_cast<long long>(number)) &&
        number > -9.0e18 && number < 9.0e18) {
      std::snprintf(buffer, sizeof(buffer), "%lld", static_cast<long long>(number));
    } else {
      std::snprintf(buffer, sizeof(buffer), "%.17g", number);
    }
    value = buffer;
  } else if (valueType == kTypeString) {
    size_t valueLength = 0;
    const char* text = g_api->tostring(L, 2, &valueLength);
    value.assign(text ? text : "", valueLength);
  } else {
    return raise(L, "setfflag: expected boolean, number or string");
  }
  bool ok = false;
  if (g_env && g_env->gameHooks().setFFlag) {
    ok = g_env->gameHooks().setFFlag(std::string_view(name ? name : "", length), value);
  }
  g_api->pushboolean(L, ok ? 1 : 0);
  return 1;
}

int u1SetFpsCap(State* L) {
  double fps = 0.0;
  if (g_api->tonumberx) {
    int isNumber = 0;
    fps = g_api->tonumberx(L, 1, &isNumber);
    if (!isNumber) return raise(L, "setfpscap: expected number");
  } else if (g_api->checknumber) {
    fps = g_api->checknumber(L, 1);
  } else {
    fps = static_cast<double>(g_api->checkinteger(L, 1));
  }
  if (!(fps >= 0.0) || fps > 100000.0) return raise(L, "setfpscap: invalid fps");
  if (!g_env || !g_env->gameHooks().setFrameDelay) {
    return raise(L, "setfpscap: not available on this platform");
  }
  const double delay = fps > 0.0 ? 1.0 / fps : 0.0;
  if (!g_env->gameHooks().setFrameDelay(delay)) {
    return raise(L, "setfpscap: failed to update the frame delay");
  }
  return 0;
}

void consoleWrite(State* L, int kind) {
  size_t length = 0;
  const char* text = g_api->checklstring(L, 1, &length);
  if (g_env && g_env->platform().consoleWrite) {
    g_env->platform().consoleWrite(std::string_view(text ? text : "", length), kind);
  }
}

int u1RConsolePrint(State* L) {
  consoleWrite(L, 0);
  return 0;
}

int u1RConsoleInfo(State* L) {
  consoleWrite(L, 1);
  return 0;
}

int u1RConsoleWarn(State* L) {
  consoleWrite(L, 2);
  return 0;
}

int u1RConsoleErr(State* L) {
  consoleWrite(L, 3);
  return 0;
}

int u1RConsoleClear(State* L) {
  (void)L;
  if (g_env && g_env->platform().consoleClear) g_env->platform().consoleClear();
  return 0;
}

int u1RConsoleName(State* L) {
  size_t length = 0;
  const char* name = g_api->optlstring(L, 1, "", &length);
  if (g_env && g_env->platform().consoleName) {
    g_env->platform().consoleName(std::string_view(name ? name : "", length));
  }
  return 0;
}

int u1RConsoleInput(State* L) {
  std::string line;
  if (g_env && g_env->platform().consoleInput) line = g_env->platform().consoleInput();
  g_api->pushlstring(L, line.data(), line.size());
  return 1;
}

int u1ConsoleClear(State* L) {
  (void)L;
  if (g_env && g_env->platform().consoleClear) g_env->platform().consoleClear();
  return 0;
}

int u1MessageBox(State* L) {
  size_t textLength = 0;
  size_t titleLength = 0;
  const char* text = g_api->checklstring(L, 1, &textLength);
  const char* title = g_api->optlstring(L, 2, "UnitedOne", &titleLength);
  if (!g_env || !g_env->platform().messageBox) {
    return raise(L, "messagebox: not available on this platform");
  }
  g_env->platform().messageBox(std::string_view(text ? text : "", textLength),
                               std::string_view(title ? title : "", titleLength));
  return 0;
}

int u1RConsoleCreate(State* L) {
  (void)L;
  return 0;
}

int u1RConsoleDestroy(State* L) {
  (void)L;
  if (g_env && g_env->platform().consoleClear) g_env->platform().consoleClear();
  return 0;
}

int u1GetScriptHash(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) {
    return raise(L, "getscripthash: expected a script instance");
  }
  g_api->getfield(L, 1, "Source");
  if (g_api->type(L, -1) != kTypeString) {
    g_api->settop(L, -2);
    return raise(L, "getscripthash: could not read the script source");
  }
  size_t length = 0;
  const char* source = g_api->tostring(L, -1, &length);
  const std::string owned(source ? source : "", length);
  g_api->settop(L, -2);
  const auto digest = crypto::hash("sha256", owned);
  if (!digest) return raise(L, "getscripthash: hashing failed");
  g_api->pushlstring(L, digest->data(), digest->size());
  return 1;
}

int u1GetCustomAsset(State* L) {
  size_t length = 0;
  const char* path = g_api->checklstring(L, 1, &length);
  SandboxFilesystem* filesystem = requireFilesystem(L, "getcustomasset");
  if (!filesystem) return 0;
  const std::string relative(path ? path : "", length);
  auto data = filesystem->readFile(relative);
  if (!data) return raise(L, "getcustomasset: " + data.error().message);
  if (!g_env || !g_env->platform().customAsset) {
    return raise(L, "getcustomasset: not available on this platform");
  }
  std::string url;
  std::string error;
  if (!g_env->platform().customAsset(relative, data.value(), url, error)) {
    return raise(L, "getcustomasset: " + (error.empty() ? std::string("failed") : error));
  }
  g_api->pushlstring(L, url.data(), url.size());
  return 1;
}

int u1GetScriptBytecode(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) {
    return raise(L, "getscriptbytecode: expected a script instance");
  }
  const LuauVm::Layout& l = layout();
  void* payload = const_cast<void*>(g_api->touserdata(L, 1));
  void* instance = readField<void*>(payload, 0);
  std::string className;
  if (!instance || !readInstanceClass(instance, &className)) {
    return raise(L, "getscriptbytecode: expected a script instance");
  }
  uint64_t bytecodeOffset = 0;
  if (className == "LocalScript") {
    bytecodeOffset = l.scriptsLocalBytecode;
  } else if (className == "ModuleScript") {
    bytecodeOffset = l.scriptsModuleBytecode;
  } else {
    return raise(L, "getscriptbytecode: expected a script instance");
  }
  void* bytecode = readField<void*>(instance, bytecodeOffset);
  const void* data = bytecode ? readField<const void*>(bytecode, l.bytecodePointer) : nullptr;
  const uint32_t size = bytecode ? readField<uint32_t>(bytecode, l.bytecodeSize) : 0;
  if (!data || size == 0) {
    g_api->pushlstring(L, "", 0);
    return 1;
  }
  if (size > (16u << 20)) return raise(L, "getscriptbytecode: bytecode is too large");
  g_api->pushlstring(L, static_cast<const char*>(data), size);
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
  // Executor convention (UNC/sUNC): the value comes first, the name second.
  g_api->pushstring(L, name);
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

uint64_t closureIdentity(const void* closure, const LuauVm::Layout& l) {
  if (!closure) return 0;
  if (readField<uint8_t>(closure, l.closureIsC) != 0) {
    return readField<uint64_t>(closure, l.closureFunction);
  }
  return readField<uint64_t>(closure, l.closureProto);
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
  // Activated protos: return every live closure of this proto found on the
  // GC heap. The state tag guard keeps fake host states out of the GC walk.
  std::vector<void*> active;
  State* main = static_cast<State*>(mainState());
  if (main && readField<uint8_t>(main, 0) == 9) {
    gc::forEachObject(l, main, [&](const char* object, uint8_t tt) {
      if (tt != kTypeFunction) return;
      if (readField<uint8_t>(object, l.closureIsC) != 0) return;
      if (readField<void*>(object, l.closureProto) == child) {
        active.push_back(const_cast<char*>(object));
      }
    });
  }
  if (active.empty()) {
    g_api->createtable(L, 1, 0);
    if (!pushProtoClosure(L, closure, child)) g_api->pushnil(L);
    g_api->rawseti(L, -2, 1);
    return 1;
  }
  g_api->createtable(L, static_cast<int>(active.size()), 0);
  for (size_t i = 0; i < active.size(); ++i) {
    pushGcValue(L, active[i], kTypeFunction);
    g_api->rawseti(L, -2, static_cast<int>(i + 1));
  }
  return 1;
}

// Reads the TString* stored at `offset` inside a Proto (source / debugname).
bool readProtoString(const void* proto, uint64_t offset, std::string* out) {
  if (!proto) return false;
  const void* string = readField<const void*>(proto, offset);
  if (!string) return false;
  const LuauVm::Layout& l = layout();
  const uint32_t length = readField<uint32_t>(string, l.tstringLength);
  if (length > (1u << 20)) return false;
  const char* data = static_cast<const char*>(string) + l.tstringData;
  out->assign(data, length);
  return true;
}

// debug.getinfo(f | level, [what]): table with the standard Lua fields
// (source, short_src, func, what, currentline, name, nups, numparams,
// is_vararg). Works for Lua closures, C closures and call levels.
int u1DebugGetInfo(State* L) {
  const LuauVm::Layout& l = layout();
  const int argType = g_api->type(L, 1);
  void* closure = nullptr;
  const void* funcSlot = nullptr;
  bool fromFrame = false;
  if (argType == kTypeFunction) {
    closure = const_cast<void*>(g_api->topointer(L, 1));
  } else if (argType == kTypeNumber) {
    const int level = g_api->checkinteger(L, 1);
    char* ci = readField<char*>(L, l.stateCi);
    char* baseCi = readField<char*>(L, l.stateBaseCi);
    if (!ci || !baseCi || level < 0) return raise(L, "debug.getinfo: level out of range");
    char* target = ci - static_cast<uint64_t>(level) * l.callInfoSize;
    if (target < baseCi) return raise(L, "debug.getinfo: level out of range");
    funcSlot = readField<char*>(target, l.callInfoFunc);
    if (!funcSlot || readField<uint32_t>(funcSlot, l.tvalueTag) != kTagFunction) {
      return raise(L, "debug.getinfo: invalid frame");
    }
    closure = readField<void*>(funcSlot, 0);
    fromFrame = true;
  } else {
    return raise(L, "debug.getinfo: expected function or level");
  }
  if (!closure) return raise(L, "debug.getinfo: expected function or level");
  const bool isC = readField<uint8_t>(closure, l.closureIsC) != 0;
  void* proto = isC ? nullptr : readField<void*>(closure, l.closureProto);
  int nups = 0;
  int numparams = 0;
  int isVararg = 0;
  std::string source;
  std::string name;
  if (isC) {
    nups = readField<uint8_t>(closure, l.closureNupvalues);
    source = "=[C]";
  } else if (proto) {
    nups = readField<uint8_t>(proto, l.protoNups);
    numparams = readField<uint8_t>(proto, l.protoNumParams);
    isVararg = readField<uint8_t>(proto, l.protoIsVararg);
    readProtoString(proto, l.protoSource, &source);
    readProtoString(proto, l.protoDebugName, &name);
  }
  if (source.empty()) source = "=?";
  std::string shortSrc = source;
  if (!shortSrc.empty() && (shortSrc[0] == '=' || shortSrc[0] == '@')) shortSrc.erase(shortSrc.begin());
  if (shortSrc.size() > 60) shortSrc.resize(60);
  const char* what = isC ? "C" : "Lua";
  g_api->createtable(L, 0, 9);
  g_api->pushlstring(L, source.data(), source.size());
  g_api->setfield(L, -2, "source");
  g_api->pushlstring(L, shortSrc.data(), shortSrc.size());
  g_api->setfield(L, -2, "short_src");
  if (fromFrame) {
    pushRawTValue(L, funcSlot);
  } else {
    g_api->pushvalue(L, 1);
  }
  g_api->setfield(L, -2, "func");
  g_api->pushlstring(L, what, std::strlen(what));
  g_api->setfield(L, -2, "what");
  g_api->pushinteger(L, -1);
  g_api->setfield(L, -2, "currentline");
  g_api->pushlstring(L, name.data(), name.size());
  g_api->setfield(L, -2, "name");
  g_api->pushinteger(L, nups);
  g_api->setfield(L, -2, "nups");
  g_api->pushinteger(L, numparams);
  g_api->setfield(L, -2, "numparams");
  g_api->pushinteger(L, isVararg != 0 ? 1 : 0);
  g_api->setfield(L, -2, "is_vararg");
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
  if (g_env->startHttpRequest(L, request, 0)) {
    if (yieldForHttp(L)) return 0;
    g_env->finishHttp(L);
  }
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

// ---------------------------------------------------------------------------
// GC heap walk, instance enumeration, hooks, cache and platform tables.
// ---------------------------------------------------------------------------

// Global holding the hook registry table (id -> { hook, original, anchors }).
constexpr const char* kHooksKey = "__unitedone_hooks";
// Global the compiled hook trampoline resolves the C dispatcher from, and the
// table that caches the compiled trampoline protos (indexed by upvalue count).
constexpr const char* kHookDispatchKey = "__unitedone_hook_dispatch";
constexpr const char* kHookTrampolinesKey = "__unitedone_hook_trampolines";

// State saved for a hooked closure. C closures are patched in place (their
// header already has room for c.cont/c.f); Lua closures keep their object
// layout and get their proto swapped for a compiled trampoline proto.
struct HookRecord {
  int id = 0;
  uint8_t isC = 0;
  uint8_t nupvalues = 0;
  uint8_t preload = 0;
  uint8_t stacksize = 0;
  void* env = nullptr;
  void* proto = nullptr;  // Lua: Proto*, C: debugname
  unsigned char savedSlot0[16] = {};  // bytes at closure+0x20 (upref0 / cont+f)
};

std::unordered_map<void*, HookRecord> g_hooks;
int g_nextHookId = 0;
void* g_hooksTable = nullptr;
std::unordered_set<const void*> g_uncachedUserdata;

int u1HookTrampoline(State* L);
int u1HookDispatch(State* L);

// Direct userdata access (global_State.udatadirect[tag]) hooks. The VM calls
// the registered handler pointers instead of looking metamethods up on the
// metatable, so hookmetamethod patches the cached metamethod TValue and the
// handler pointer for the object's tag.
struct DirectHookRecord {
  void* originalFn = nullptr;
  void* originalF = nullptr;
  void* markerClosure = nullptr;
};

std::unordered_map<uint64_t, DirectHookRecord> g_directHooks;  // tag * 4 + kind

// Instance* stored in the DataModel userdata payload (payload[0]), captured at
// install time so the identity check works from any call context.
void* g_gameInstanceObject = nullptr;
// Engine __index/__namecall closures captured before the instance metatable is
// wrapped, used to forward everything that is not the HttpGet shim.
alignas(8) unsigned char g_instanceIndexOriginalTv[32] = {};
alignas(8) unsigned char g_instanceNamecallOriginalTv[32] = {};
bool g_instanceIndexOriginalValid = false;
bool g_instanceNamecallOriginalValid = false;

int u1DirectOld(State* L);
int u1NamecallTrampoline(State* L, void* udata, int atom, uint16_t* cachedslot, int utag);
void u1IndexTrampoline(State* L, void* udata, int atom, uint16_t* cachedslot, int utag);
void u1NewindexTrampoline(State* L, void* udata, int atom, uint16_t* cachedslot, int utag);

void* mainState() { return g_env ? g_env->installedState() : nullptr; }

// Pushes a raw TValue { object, tag } (GC object or lightuserdata pointer).
void pushGcValue(State* L, void* object, uint32_t tag) {
  const LuauVm::Layout& l = layout();
  alignas(8) unsigned char tvalue[32] = {};
  const uint64_t address = reinterpret_cast<uint64_t>(object);
  std::memcpy(tvalue, &address, sizeof(address));
  std::memcpy(tvalue + l.tvalueTag, &tag, sizeof(tag));
  pushRawTValue(L, tvalue);
}

// lua_clonefunction gives the clone the caller's globals table instead of the
// source closure's environment; restore it on the clone at the top of the stack.
void restoreClonedEnv(State* L, void* sourceClosure) {
  const LuauVm::Layout& l = layout();
  if (!g_api->setfenv) return;
  void* env = readField<void*>(sourceClosure, l.closureEnv);
  if (!env) return;
  pushGcValue(L, env, kTypeTable);
  g_api->setfenv(L, -2);
}

bool readInstanceClass(void* instance, std::string* out) {
  const LuauVm::Layout& l = layout();
  if (!instance) return false;
  void* descriptor = readField<void*>(instance, l.instanceClassDescriptor);
  if (!descriptor) return false;
  void* name = readField<void*>(descriptor, l.classDescriptorName);
  return gc::readString(name, out, 128);
}

// Collects the addresses of all live Instance userdata objects (deduplicated
// by their Instance pointer). `filter` selects which instances are kept.
enum class InstanceFilter { kAll, kNilParent, kScripts, kModuleScripts, kRunningScripts };

// Luau's incremental GC only sweeps unreachable objects while allocating, so a
// heap walk right after a burst of script activity still sees dead userdata.
// Allocate and drop a few large strings to drive the collector through a cycle
// before the instance lists are built.
void nudgeGarbageCollector(State* L) {
  if (!L || !g_api || !g_api->pushlstring || !g_api->settop || !g_api->gettop ||
      !g_api->checkstack) {
    return;
  }
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 4);
  std::vector<char> block(1 << 20, 'u');
  for (int i = 0; i < 8; ++i) {
    g_api->pushlstring(L, block.data(), block.size());
    g_api->settop(L, top);
  }
}

std::vector<char*> collectInstanceUserdata(InstanceFilter filter) {
  std::vector<char*> result;
  const LuauVm::Layout& l = layout();
  State* main = static_cast<State*>(mainState());
  if (!main) return result;
  std::unordered_set<void*> seen;
  gc::forEachObject(l, main, [&](const char* object, uint8_t tt) {
    if (tt != 8) return;
    if (readField<uint8_t>(object, l.gcObjectTag) != l.instanceUserdataTag) return;
    char* userdata = const_cast<char*>(object);
    void* instance = readField<void*>(userdata, l.gcHeaderSize);
    if (!instance) return;
    if (!seen.insert(instance).second) return;
    if (filter != InstanceFilter::kAll) {
      if (filter == InstanceFilter::kNilParent) {
        if (readField<void*>(instance, l.instanceParent) != nullptr) return;
      } else {
        std::string className;
        if (!readInstanceClass(instance, &className)) return;
        const bool isModule = className == "ModuleScript";
        // getscripts lists the scripts that carry client bytecode; server-side
        // Script instances replicate without bytecode on the client.
        const bool isScript = className == "LocalScript";
        if (filter == InstanceFilter::kScripts && !isScript && !isModule) return;
        if (filter == InstanceFilter::kModuleScripts && !isModule) return;
        if (filter == InstanceFilter::kRunningScripts && !isModule && className != "LocalScript") return;
      }
    }
    result.push_back(userdata);
  });
  return result;
}

// Finds the environment table of a script instance: the table whose `script`
// global is the instance userdata.
void* findScriptEnv(State* L, void* instance) {
  const LuauVm::Layout& l = layout();
  State* main = static_cast<State*>(mainState());
  if (!main || !instance || !g_api->rawget || !g_api->touserdata) return nullptr;
  std::vector<char*> tables;
  gc::forEachObject(l, main, [&](const char* object, uint8_t tt) {
    if (tt == 6) tables.push_back(const_cast<char*>(object));
  });
  if (tables.empty()) return nullptr;
  g_api->checkstack(L, 8);
  const int base = g_api->gettop(L);
  void* found = nullptr;
  for (char* table : tables) {
    pushGcValue(L, table, kTypeTable);
    g_api->pushstring(L, "script");
    g_api->rawget(L, -2);
    if (g_api->type(L, -1) == kTypeUserdata) {
      const char* payload = static_cast<const char*>(g_api->touserdata(L, -1));
      if (payload && readField<void*>(payload, 0) == instance) found = table;
    }
    g_api->settop(L, base);
    if (found) break;
  }
  return found;
}

int u1GetGc(State* L) {
  const LuauVm::Layout& l = layout();
  State* main = static_cast<State*>(mainState());
  if (!main) return raise(L, "getgc: Lua state is not available");
  bool includeTables = false;
  if (g_api->type(L, 1) == kTypeBoolean) includeTables = g_api->toboolean(L, 1) != 0;
  std::vector<void*> objects;
  std::vector<uint32_t> tags;
  objects.reserve(1024);
  tags.reserve(1024);
  gc::forEachObject(l, main, [&](const char* object, uint8_t tt) {
    if (tt == 7 || tt == 8 || tt == 9 || (includeTables && tt == 6)) {
      objects.push_back(const_cast<char*>(object));
      tags.push_back(tt);
    }
  });
  g_api->checkstack(L, 2);
  g_api->createtable(L, static_cast<int>(objects.size()), 0);
  for (size_t i = 0; i < objects.size(); ++i) {
    pushGcValue(L, objects[i], tags[i]);
    g_api->rawseti(L, -2, static_cast<int>(i + 1));
  }
  return 1;
}

int u1GetGco(State* L) {
  const LuauVm::Layout& l = layout();
  g_api->checkany(L, 1);
  const int t = g_api->type(L, 1);
  const void* pointer = nullptr;
  if (t == kTypeTable || t == kTypeFunction || t == kTypeThread || t == kTypeString) {
    pointer = g_api->topointer(L, 1);
  } else if (t == kTypeUserdata) {
    const char* payload = static_cast<const char*>(g_api->topointer(L, 1));
    if (payload) pointer = payload - l.gcHeaderSize;
  }
  if (!pointer) {
    g_api->pushnil(L);
    return 1;
  }
  pushGcValue(L, const_cast<void*>(pointer), 2);  // LUA_TLIGHTUSERDATA
  return 1;
}

int pushInstanceList(State* L, InstanceFilter filter, const char* name) {
  if (filter == InstanceFilter::kAll || filter == InstanceFilter::kNilParent) {
    nudgeGarbageCollector(L);
  }
  std::vector<char*> userdata = collectInstanceUserdata(filter);
  if (userdata.empty() && filter == InstanceFilter::kAll) {
    return raise(L, std::string(name) + ": no instances found");
  }
  g_api->checkstack(L, 2);
  g_api->createtable(L, static_cast<int>(userdata.size()), 0);
  for (size_t i = 0; i < userdata.size(); ++i) {
    pushGcValue(L, userdata[i], kTypeUserdata);
    g_api->rawseti(L, -2, static_cast<int>(i + 1));
  }
  return 1;
}

int u1GetInstances(State* L) { return pushInstanceList(L, InstanceFilter::kAll, "getinstances"); }
int u1GetNilInstances(State* L) {
  return pushInstanceList(L, InstanceFilter::kNilParent, "getnilinstances");
}
int u1GetScripts(State* L) { return pushInstanceList(L, InstanceFilter::kScripts, "getscripts"); }
int u1GetLoadedModules(State* L) {
  return pushInstanceList(L, InstanceFilter::kModuleScripts, "getloadedmodules");
}
int u1GetRunningScripts(State* L) {
  return pushInstanceList(L, InstanceFilter::kRunningScripts, "getrunningscripts");
}

int u1GetSenV(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "getsenv: expected a script instance");
  const char* payload = static_cast<const char*>(g_api->touserdata(L, 1));
  void* instance = payload ? readField<void*>(payload, 0) : nullptr;
  if (!instance) return raise(L, "getsenv: expected a script instance");
  void* env = findScriptEnv(L, instance);
  if (!env) return raise(L, "getsenv: could not find the script environment");
  pushGcValue(L, env, kTypeTable);
  return 1;
}

int u1GetScriptClosure(State* L) {
  const LuauVm::Layout& l = layout();
  State* main = static_cast<State*>(mainState());
  if (!main) return raise(L, "getscriptclosure: Lua state is not available");
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "getscriptclosure: expected a script instance");
  const char* payload = static_cast<const char*>(g_api->touserdata(L, 1));
  void* instance = payload ? readField<void*>(payload, 0) : nullptr;
  if (!instance) return raise(L, "getscriptclosure: expected a script instance");
  void* env = findScriptEnv(L, instance);
  if (!env) return raise(L, "getscriptclosure: could not find the script environment");
  char* chosen = nullptr;
  char* fallback = nullptr;
  gc::forEachObject(l, main, [&](const char* object, uint8_t tt) {
    if (tt != 7) return;
    if (readField<uint8_t>(object, l.closureIsC) != 0) return;
    if (readField<void*>(object, l.closureEnv) != env) return;
    char* closure = const_cast<char*>(object);
    if (!fallback) fallback = closure;
    void* proto = readField<void*>(closure, l.closureProto);
    if (proto && readField<uint8_t>(proto, l.protoNups) == 0 && !chosen) chosen = closure;
  });
  char* closure = chosen ? chosen : fallback;
  if (!closure) return raise(L, "getscriptclosure: no closure found for this script");
  g_api->checkstack(L, 4);
  pushGcValue(L, closure, kTypeFunction);
  g_api->clonefunction(L, -1);
  restoreClonedEnv(L, closure);
  g_api->remove(L, -2);
  return 1;
}

int u1GetCallingScript(State* L) {
  const LuauVm::Layout& l = layout();
  if (!g_api->rawget) return raise(L, "getcallingscript: rawget is unavailable");
  const int base = g_api->gettop(L);
  g_api->checkstack(L, 8);
  char* ci = readField<char*>(L, l.stateCi);
  char* baseCi = readField<char*>(L, l.stateBaseCi);
  for (char* frame = ci; frame && baseCi && frame > baseCi; frame -= l.callInfoSize) {
    char* func = readField<char*>(frame, l.callInfoFunc);
    void* closure = func ? readField<void*>(func, 0) : nullptr;
    if (!closure || readField<uint8_t>(closure, l.closureIsC) != 0) continue;
    void* env = readField<void*>(closure, l.closureEnv);
    if (!env) continue;
    pushGcValue(L, env, kTypeTable);
    g_api->pushstring(L, "script");
    g_api->rawget(L, -2);
    if (g_api->type(L, -1) == kTypeUserdata) {
      g_api->remove(L, -2);
      return 1;
    }
    g_api->settop(L, base);
  }
  g_api->settop(L, base);
  g_api->pushnil(L);
  return 1;
}

int u1GetReg(State* L) {
  const LuauVm::Layout& l = layout();
  void* g = readField<void*>(L, l.stateGlobal);
  void* main = g ? readField<void*>(g, l.stateRegistry) : nullptr;
  void* globals = main ? readField<void*>(main, l.stateGlobalsTable) : nullptr;
  if (!globals) return raise(L, "getreg: the registry is not available");
  pushGcValue(L, globals, kTypeTable);
  return 1;
}


// ------------------------------------------------------------ reflection --

// Interned Name object (0x20 bytes): the string is stored inline at +0 when
// short (length byte at +0x17 below 0x80), otherwise +0 is a heap pointer and
// +8 holds the length while the length byte carries 0x80.
bool readNameString(void* nameObject, std::string* out) {
  const LuauVm::Layout& l = layout();
  if (!nameObject) return false;
  const uint8_t lengthByte = readField<uint8_t>(nameObject, l.nameLength);
  if ((lengthByte & 0x80) != 0) {
    void* data = readField<void*>(nameObject, 0);
    const uint64_t length = readField<uint64_t>(nameObject, 8);
    if (!data || length > 256) return false;
    out->assign(static_cast<const char*>(data), static_cast<size_t>(length));
    return true;
  }
  out->assign(static_cast<const char*>(nameObject), lengthByte);
  return true;
}

// Walks Instance -> ClassDescriptor -> property vector (16-byte entries whose
// first field is the PropertyDescriptor*), matching the descriptor's interned
// Name. `scriptable` receives the descriptor's Scriptable flag bit.
void* findPropertyDescriptor(void* instance, const std::string& name, bool* scriptable) {
  const LuauVm::Layout& l = layout();
  if (!instance) return nullptr;
  void* classDescriptor = readField<void*>(instance, l.instanceClassDescriptor);
  if (!classDescriptor) return nullptr;
  void* entries = readField<void*>(classDescriptor, l.classDescriptorProperties);
  const uint64_t count = readField<uint64_t>(classDescriptor, l.classDescriptorProperties + 8);
  if (!entries || count == 0 || count > 4096) return nullptr;
  for (uint64_t i = 0; i < count; ++i) {
    void* descriptor = readField<void*>(entries, i * l.propertyEntrySize);
    if (!descriptor) continue;
    std::string propertyName;
    if (!readNameString(readField<void*>(descriptor, l.propertyDescriptorName), &propertyName)) continue;
    if (propertyName != name) continue;
    if (scriptable) {
      const uint8_t flags = readField<uint8_t>(descriptor, l.propertyDescriptorFlags);
      *scriptable = (flags & l.propertyScriptableBit) != 0;
    }
    return descriptor;
  }
  return nullptr;
}

void* instancePointerArg(State* L, int index) {
  if (g_api->type(L, index) != kTypeUserdata) return nullptr;
  const char* payload = static_cast<const char*>(g_api->touserdata(L, index));
  return payload ? readField<void*>(payload, 0) : nullptr;
}

// Per-instance scriptability overrides recorded by setscriptable. Class
// descriptors are shared by every instance of a class, so the override is
// tracked per Instance* instead of writing back into the descriptor.
std::unordered_map<void*, std::unordered_map<std::string, bool>> g_scriptableOverrides;

bool scriptableOverride(void* instance, const std::string& name, bool* value) {
  auto it = g_scriptableOverrides.find(instance);
  if (it == g_scriptableOverrides.end()) return false;
  auto entry = it->second.find(name);
  if (entry == it->second.end()) return false;
  *value = entry->second;
  return true;
}

int u1IsScriptable(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "isscriptable: expected an Instance");
  size_t nameLength = 0;
  const char* name = g_api->checklstring(L, 2, &nameLength);
  const std::string property(name ? name : "", nameLength);
  void* instance = instancePointerArg(L, 1);
  bool scriptable = false;
  if (!findPropertyDescriptor(instance, property, &scriptable)) {
    g_api->pushboolean(L, 0);
    return 1;
  }
  bool overridden = false;
  if (scriptableOverride(instance, property, &overridden)) scriptable = overridden;
  g_api->pushboolean(L, scriptable ? 1 : 0);
  return 1;
}

int u1SetScriptable(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "setscriptable: expected an Instance");
  size_t nameLength = 0;
  const char* name = g_api->checklstring(L, 2, &nameLength);
  const std::string property(name ? name : "", nameLength);
  g_api->checktype(L, 3, kTypeBoolean);
  const bool value = g_api->toboolean(L, 3) != 0;
  void* instance = instancePointerArg(L, 1);
  bool scriptable = false;
  if (!findPropertyDescriptor(instance, property, &scriptable)) {
    return raise(L, "setscriptable: " + property + " is not a valid property");
  }
  bool previous = scriptable;
  scriptableOverride(instance, property, &previous);
  g_scriptableOverrides[instance][property] = value;
  g_api->pushboolean(L, previous ? 1 : 0);
  return 1;
}

// Hidden (non-scriptable) property access: the engine's own property lookup
// refuses non-scriptable properties, so the descriptor's Scriptable bit is
// raised for the duration of one protected lua_getfield / lua_setfield on the
// instance userdata and restored immediately afterwards.
struct HiddenPropertyCall {
  const char* name = nullptr;
  bool set = false;
};

void u1HiddenPropertyBody(State* L, void* ud) {
  auto* call = static_cast<HiddenPropertyCall*>(ud);
  if (call->set) {
    g_api->setfield(L, -2, call->name);
  } else {
    g_api->getfield(L, -1, call->name);
  }
}

bool hiddenPropertyApiAvailable() {
  return g_api->rawrunprotected && g_api->gettop && g_api->settop && g_api->pushvalue &&
         g_api->getfield && g_api->setfield;
}

// Pushes the instance copy (and the value for a write) and runs the property
// access under luaD_rawrunprotected with the Scriptable bit raised. Returns
// the stack top captured before pushing; `status` is the protected call result.
int runHiddenProperty(State* L, void* descriptor, const std::string& property, bool set, int valueIndex,
                      int& status) {
  const LuauVm::Layout& l = layout();
  using ProtectedFunction = void (*)(State*, void*);
  using RawRunProtected = int (*)(State*, ProtectedFunction, void*);
  auto runProtected = reinterpret_cast<RawRunProtected>(g_api->rawrunprotected);
  g_api->checkstack(L, 8);
  const int top = g_api->gettop(L);
  g_api->pushvalue(L, 1);
  if (set) g_api->pushvalue(L, valueIndex);
  const uint8_t flags = readField<uint8_t>(descriptor, l.propertyDescriptorFlags);
  const bool raised = (flags & l.propertyScriptableBit) == 0;
  if (raised) {
    writeField<uint8_t>(descriptor, l.propertyDescriptorFlags,
                        static_cast<uint8_t>(flags | l.propertyScriptableBit));
  }
  HiddenPropertyCall call;
  call.name = property.c_str();
  call.set = set;
  status = runProtected(L, +u1HiddenPropertyBody, &call);
  if (raised) writeField<uint8_t>(descriptor, l.propertyDescriptorFlags, flags);
  return top;
}

int u1GetHiddenProperty(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "gethiddenproperty: expected an Instance");
  size_t nameLength = 0;
  const char* name = g_api->checklstring(L, 2, &nameLength);
  const std::string property(name ? name : "", nameLength);
  void* instance = instancePointerArg(L, 1);
  bool scriptable = false;
  void* descriptor = findPropertyDescriptor(instance, property, &scriptable);
  if (!descriptor) return raise(L, "gethiddenproperty: " + property + " is not a valid property");
  if (!hiddenPropertyApiAvailable()) return raise(L, "gethiddenproperty: protected calls are unavailable");
  int status = 0;
  const int top = runHiddenProperty(L, descriptor, property, false, 0, status);
  if (status != 0) {
    g_api->settop(L, top);
    return raise(L, "gethiddenproperty: could not read " + property);
  }
  g_api->remove(L, -2);  // drop the instance copy, keep the value on top
  g_api->pushboolean(L, scriptable ? 0 : 1);
  return 2;
}

int u1SetHiddenProperty(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "sethiddenproperty: expected an Instance");
  size_t nameLength = 0;
  const char* name = g_api->checklstring(L, 2, &nameLength);
  const std::string property(name ? name : "", nameLength);
  g_api->checkany(L, 3);
  void* instance = instancePointerArg(L, 1);
  bool scriptable = false;
  void* descriptor = findPropertyDescriptor(instance, property, &scriptable);
  if (!descriptor) return raise(L, "sethiddenproperty: " + property + " is not a valid property");
  if (!hiddenPropertyApiAvailable()) return raise(L, "sethiddenproperty: protected calls are unavailable");
  int status = 0;
  const int top = runHiddenProperty(L, descriptor, property, true, 3, status);
  g_api->settop(L, top);
  if (status != 0) {
    g_api->pushboolean(L, 0);
    const std::string message = "sethiddenproperty: could not set " + property;
    g_api->pushlstring(L, message.data(), message.size());
    return 2;
  }
  g_api->pushboolean(L, 1);
  return 1;
}

// --------------------------------------------- callbacks and connections --

constexpr const char* kCallbacksKey = "__unitedone_callbacks";
constexpr const char* kConnectionsKey = "__unitedone_connections";

constexpr const char* kHttpThreadsKey = "__unitedone_http_threads";

// Pushes genv[key], creating the table when missing (nil when the executor
// environment is absent).
void pushOrCreateEnvTable(State* L, const char* key, int reserve) {
  g_api->getfield(L, kGlobalsIndex, kGenvKey);
  if (g_api->type(L, -1) != kTypeTable) {
    g_api->settop(L, g_api->gettop(L) - 1);
    g_api->pushnil(L);
    return;
  }
  g_api->getfield(L, -1, key);
  if (g_api->type(L, -1) == kTypeTable) {
    g_api->remove(L, -2);
    return;
  }
  g_api->settop(L, g_api->gettop(L) - 1);
  g_api->createtable(L, 0, reserve);
  g_api->pushvalue(L, -1);
  g_api->setfield(L, -3, key);
  g_api->remove(L, -2);
}

// Pushes env[key] (nil when the executor environment is missing).
void pushEnvTable(State* L, const char* key) {
  g_api->getfield(L, kGlobalsIndex, kGenvKey);
  if (g_api->type(L, -1) != kTypeTable) {
    g_api->settop(L, g_api->gettop(L) - 1);
    g_api->pushnil(L);
    return;
  }
  g_api->getfield(L, -1, key);
  g_api->remove(L, -2);
}

// Pushes the two-word key that identifies a signal: the event descriptor
// (one per class/event) and the owning Instance. Every `instance.Event` access
// allocates a fresh userdata and signal object around the same
// (descriptor, instance) pair, so the wrapper address cannot be the key.
bool pushSignalKey(State* L, int index) {
  if (g_api->type(L, index) != kTypeUserdata) return false;
  const char* payload = static_cast<const char*>(g_api->touserdata(L, index));
  if (!payload) return false;
  void* signal = readField<void*>(payload, 0);
  if (!signal) return false;
  void* descriptor = readField<void*>(signal, 0);
  void* instance = readField<void*>(signal, 0x18);
  if (!descriptor || !instance) return false;
  pushGcValue(L, descriptor, 2);
  pushGcValue(L, instance, 2);
  return true;
}

// Pushes connections[descriptor][instance] when it exists.
bool pushSignalList(State* L, int tableIndex, int signalIndex) {
  const int base = g_api->gettop(L);
  if (!pushSignalKey(L, signalIndex)) return false;
  const int descIndex = base + 1;
  const int instIndex = base + 2;
  g_api->rawget(L, tableIndex);
  if (g_api->type(L, instIndex) != kTypeTable) {
    g_api->settop(L, base);
    return false;
  }
  g_api->pushvalue(L, descIndex);
  g_api->rawget(L, instIndex);
  g_api->remove(L, instIndex);
  if (g_api->type(L, -1) != kTypeTable) {
    g_api->settop(L, base);
    return false;
  }
  return true;
}

// Pushes connections[descriptor][instance], creating the subtable and the
// record list when missing.
bool pushOrCreateSignalList(State* L, int tableIndex, int signalIndex) {
  const int base = g_api->gettop(L);
  if (pushSignalList(L, tableIndex, signalIndex)) return true;
  g_api->settop(L, base);
  if (!pushSignalKey(L, signalIndex)) return false;
  const int descIndex = base + 1;
  const int instIndex = base + 2;
  g_api->pushvalue(L, instIndex);
  g_api->rawget(L, tableIndex);
  if (g_api->type(L, base + 3) != kTypeTable) {
    g_api->settop(L, instIndex);
    g_api->createtable(L, 0, 2);
    g_api->pushvalue(L, instIndex);
    g_api->pushvalue(L, base + 3);
    g_api->rawset(L, tableIndex);
  }
  g_api->createtable(L, 0, 4);
  g_api->pushvalue(L, descIndex);
  g_api->pushvalue(L, base + 4);
  g_api->rawset(L, base + 3);
  g_api->pushvalue(L, base + 4);
  g_api->replace(L, descIndex);
  g_api->remove(L, base + 2);
  g_api->remove(L, base + 2);
  return true;
}

// Records `instance[property] = function` writes into the hidden callbacks
// table (lightuserdata(Instance*) -> { [property] = function }). Callback
// properties such as BindableFunction.OnInvoke are write-only from Lua, so the
// assignment is the only place the engine-side value is visible.
void recordCallbackWrite(State* L) {
  if (!g_api || g_api->type(L, 1) != kTypeUserdata || g_api->type(L, 2) != kTypeString ||
      g_api->type(L, 3) != kTypeFunction) {
    return;
  }
  const LuauVm::Layout& l = layout();
  const char* payload = static_cast<const char*>(g_api->touserdata(L, 1));
  if (!payload ||
      readField<uint8_t>(payload - l.gcHeaderSize, l.gcObjectTag) != l.instanceUserdataTag) {
    return;
  }
  void* instance = readField<void*>(payload, 0);
  if (!instance) return;
  size_t keyLength = 0;
  const char* key = g_api->tostring(L, 2, &keyLength);
  if (!key || keyLength == 0) return;
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 16);
  pushEnvTable(L, kCallbacksKey);
  if (g_api->type(L, -1) != kTypeTable) {
    g_api->settop(L, top);
    return;
  }
  pushGcValue(L, instance, 2);
  g_api->rawget(L, -2);
  if (g_api->type(L, -1) != kTypeTable) {
    g_api->settop(L, top + 1);
    g_api->createtable(L, 0, 4);
    pushGcValue(L, instance, 2);
    g_api->pushvalue(L, -2);
    g_api->rawset(L, top + 1);
  }
  g_api->pushlstring(L, key, keyLength);
  g_api->pushvalue(L, 3);
  g_api->rawset(L, -3);
  g_api->settop(L, top);
}

bool isSignalConnectName(const char* name, size_t length) {
  return (length == 7 && std::memcmp(name, "Connect", 7) == 0) ||
         (length == 4 && std::memcmp(name, "Once", 4) == 0) ||
         (length == 15 && std::memcmp(name, "ConnectParallel", 15) == 0);
}

int u1TrackedConnect(State* L);
int u1ConnFire(State* L);
int u1ConnDefer(State* L);
int u1ConnDisconnect(State* L);
int u1ConnSetEnabled(State* L);

// Signal __index wrapper (upvalue 1 = the engine's __index). Methods are
// returned by the engine unchanged; the connection methods are wrapped so the
// connection can be tracked for getconnections / firesignal.
int u1SignalIndex(State* L) {
  const int n = g_api->gettop(L);
  g_api->checkstack(L, 16);
  g_api->pushvalue(L, kUpvalue1);
  for (int i = 1; i <= n; ++i) g_api->pushvalue(L, i);
  g_api->call(L, n, 1);
  // Only executor scripts get wrapped connections: every signal member access
  // in the game (CoreScripts and game scripts alike) goes through this
  // metatable shim, and wrapping their Connect/Once calls allocates closures
  // and records they never need.
  if (!g_env || !g_env->isExecutorThread(L)) return 1;
  if (n < 2 || g_api->type(L, 2) != kTypeString || g_api->type(L, -1) != kTypeFunction) {
    return 1;
  }
  size_t length = 0;
  const char* key = g_api->tostring(L, 2, &length);
  if (!key || !isSignalConnectName(key, length)) return 1;
  const bool once = length == 4;
  g_api->pushvalue(L, -1);
  g_api->pushvalue(L, 1);
  g_api->pushboolean(L, once ? 1 : 0);
  g_api->pushcclosurek(L, u1TrackedConnect, "Connect", 3, nullptr);
  g_api->replace(L, -2);
  return 1;
}

// Pushes the running Lua thread: lua_pushthread when the build exports it,
// otherwise the first result of coroutine.running().
bool pushRunningThread(State* L) {
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 8);
  if (g_api->pushthread) {
    g_api->pushthread(L);
    if (g_api->type(L, -1) == kTypeThread) return true;
    g_api->settop(L, top);
  }
  g_api->getfield(L, kGlobalsIndex, "coroutine");
  if (g_api->type(L, -1) == kTypeTable) {
    g_api->getfield(L, -1, "running");
    if (g_api->type(L, -1) == kTypeFunction) {
      g_api->call(L, 0, 1);
      if (g_api->type(L, -1) == kTypeThread) {
        g_api->remove(L, top + 1);
        return true;
      }
    }
  }
  g_api->settop(L, top);
  return false;
}

// Connection method wrapper: upvalue 1 = original Connect/Once/ConnectParallel,
// upvalue 2 = signal, upvalue 3 = once flag. Calls the engine method and records
// the resulting connection in the hidden connections table.
int u1TrackedConnect(State* L) {
  const int n = g_api->gettop(L);
  g_api->checkstack(L, 32);
  // `sig:Connect(fn)` arrives as (signal, fn) and `sig.Connect(fn)` as (fn);
  // the engine method wants (self, fn, ...), so drop the duplicate self.
  const bool selfPassed = n >= 2 || (n >= 1 && g_api->type(L, 1) != kTypeFunction);
  const int firstArg = selfPassed ? 2 : 1;
  g_api->pushvalue(L, kUpvalue1);
  g_api->pushvalue(L, kUpvalue2);
  for (int i = firstArg; i <= n; ++i) g_api->pushvalue(L, i);
  g_api->call(L, n - firstArg + 2, 1);
  const int connIndex = n + 1;
  pushEnvTable(L, kConnectionsKey);
  const int tableIndex = connIndex + 1;
  if (g_api->type(L, tableIndex) != kTypeTable) {
    g_api->settop(L, connIndex);
    return 1;
  }
  if (!pushOrCreateSignalList(L, tableIndex, kUpvalue2)) {
    g_api->settop(L, connIndex);
    return 1;
  }
  const int listIndex = g_api->gettop(L);
  g_api->createtable(L, 0, 12);
  const int recordIndex = g_api->gettop(L);
  if (n >= 2 && g_api->type(L, 2) == kTypeFunction) {
    g_api->pushvalue(L, 2);
  } else if (n >= 1 && g_api->type(L, 1) == kTypeFunction) {
    g_api->pushvalue(L, 1);
  } else {
    g_api->pushnil(L);
  }
  g_api->setfield(L, recordIndex, "Function");
  g_api->pushvalue(L, connIndex);
  g_api->setfield(L, recordIndex, "Connection");
  g_api->pushvalue(L, kUpvalue3);
  g_api->setfield(L, recordIndex, "Once");
  g_api->pushboolean(L, 1);
  g_api->setfield(L, recordIndex, "Enabled");
  g_api->pushboolean(L, 0);
  g_api->setfield(L, recordIndex, "ForeignState");
  g_api->pushboolean(L, 1);
  g_api->setfield(L, recordIndex, "LuaConnection");
  if (pushRunningThread(L)) g_api->setfield(L, recordIndex, "Thread");
  g_api->pushvalue(L, recordIndex);
  g_api->pushcclosurek(L, u1ConnFire, "Fire", 1, nullptr);
  g_api->setfield(L, recordIndex, "Fire");
  g_api->pushvalue(L, recordIndex);
  g_api->pushcclosurek(L, u1ConnDefer, "Defer", 1, nullptr);
  g_api->setfield(L, recordIndex, "Defer");
  g_api->pushvalue(L, recordIndex);
  g_api->pushcclosurek(L, u1ConnDisconnect, "Disconnect", 1, nullptr);
  g_api->setfield(L, recordIndex, "Disconnect");
  g_api->pushvalue(L, recordIndex);
  g_api->pushboolean(L, 1);
  g_api->pushcclosurek(L, u1ConnSetEnabled, "Enable", 2, nullptr);
  g_api->setfield(L, recordIndex, "Enable");
  g_api->pushvalue(L, recordIndex);
  g_api->pushboolean(L, 0);
  g_api->pushcclosurek(L, u1ConnSetEnabled, "Disable", 2, nullptr);
  g_api->setfield(L, recordIndex, "Disable");
  int count = 0;
  g_api->getfield(L, listIndex, "__n");
  if (g_api->type(L, -1) == kTypeNumber && g_api->tonumberx) {
    count = static_cast<int>(g_api->tonumberx(L, -1, nullptr));
  }
  g_api->settop(L, recordIndex);
  ++count;
  g_api->pushvalue(L, recordIndex);
  g_api->rawseti(L, listIndex, count);
  g_api->pushnumber(L, static_cast<double>(count));
  g_api->setfield(L, listIndex, "__n");
  g_api->settop(L, connIndex);
  return 1;
}

// Record methods are called as `connection:Fire(...)` (self = the record) or
// `connection.Fire(...)`; returns the index of the first real argument.
int connectionFirstArg(State* L, int n) {
  if (n < 1 || g_api->type(L, 1) != kTypeTable || !g_api->topointer) return 1;
  const int top = g_api->gettop(L);
  g_api->pushvalue(L, kUpvalue1);
  const void* record = g_api->topointer(L, -1);
  g_api->settop(L, top);
  return (record && g_api->topointer(L, 1) == record) ? 2 : 1;
}

int u1ConnFire(State* L) {
  const int n = g_api->gettop(L);
  const int first = connectionFirstArg(L, n);
  g_api->checkstack(L, 12);
  g_api->pushvalue(L, kUpvalue1);
  g_api->getfield(L, -1, "Enabled");
  const bool enabled = g_api->toboolean && g_api->toboolean(L, -1) != 0;
  g_api->settop(L, n);
  if (!enabled) return 0;
  g_api->pushvalue(L, kUpvalue1);
  g_api->getfield(L, -1, "Function");
  g_api->remove(L, -2);
  if (g_api->type(L, -1) == kTypeFunction) {
    for (int i = first; i <= n; ++i) g_api->pushvalue(L, i);
    g_api->call(L, n - first + 1, 0);
  } else {
    g_api->settop(L, n);
  }
  g_api->pushvalue(L, kUpvalue1);
  g_api->getfield(L, -1, "Once");
  const bool once = g_api->toboolean && g_api->toboolean(L, -1) != 0;
  g_api->settop(L, n);
  if (once) {
    g_api->pushvalue(L, kUpvalue1);
    g_api->getfield(L, -1, "Disconnect");
    if (g_api->type(L, -1) == kTypeFunction) {
      g_api->call(L, 0, 0);
    } else {
      g_api->settop(L, n);
    }
  }
  return 0;
}

int u1ConnDefer(State* L) {
  const int n = g_api->gettop(L);
  const int first = connectionFirstArg(L, n);
  g_api->checkstack(L, 16);
  g_api->getfield(L, kGlobalsIndex, "task");
  if (g_api->type(L, -1) == kTypeTable) {
    g_api->getfield(L, -1, "defer");
    g_api->remove(L, -2);
    if (g_api->type(L, -1) == kTypeFunction) {
      g_api->pushvalue(L, kUpvalue1);
      g_api->getfield(L, -1, "Function");
      g_api->remove(L, -2);
      for (int i = first; i <= n; ++i) g_api->pushvalue(L, i);
      g_api->call(L, n - first + 2, 0);
      return 0;
    }
  }
  g_api->settop(L, n);
  return u1ConnFire(L);
}

int u1ConnDisconnect(State* L) {
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 8);
  g_api->pushvalue(L, kUpvalue1);
  g_api->getfield(L, -1, "Connection");
  g_api->remove(L, -2);
  if (g_api->type(L, -1) == kTypeUserdata) {
    g_api->getfield(L, -1, "Disconnect");
    if (g_api->type(L, -1) == kTypeFunction) {
      g_api->pushvalue(L, -2);
      g_api->call(L, 1, 0);
    }
  }
  g_api->settop(L, top);
  g_api->pushvalue(L, kUpvalue1);
  g_api->pushboolean(L, 0);
  g_api->setfield(L, -2, "Enabled");
  g_api->settop(L, top);
  return 0;
}

int u1ConnSetEnabled(State* L) {
  g_api->checkstack(L, 4);
  g_api->pushvalue(L, kUpvalue1);
  g_api->pushvalue(L, kUpvalue2);
  g_api->setfield(L, -2, "Enabled");
  return 0;
}

struct CallbackPropertyRead {
  const char* key;
};

void readCallbackProperty(State* L, void* ud) {
  auto* context = static_cast<CallbackPropertyRead*>(ud);
  g_api->getfield(L, 1, context->key);
}

int u1GetCallbackValue(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "getcallbackvalue: expected an Instance");
  size_t keyLength = 0;
  const char* key = g_api->checklstring(L, 2, &keyLength);
  if (!key) return raise(L, "getcallbackvalue: expected a property name");
  const LuauVm::Layout& l = layout();
  const char* payload = static_cast<const char*>(g_api->touserdata(L, 1));
  if (!payload ||
      readField<uint8_t>(payload - l.gcHeaderSize, l.gcObjectTag) != l.instanceUserdataTag) {
    return raise(L, "getcallbackvalue: expected an Instance");
  }
  void* instance = readField<void*>(payload, 0);
  if (!instance) return raise(L, "getcallbackvalue: expected an Instance");
  g_api->checkstack(L, 16);
  const int top = g_api->gettop(L);
  // The callback is a regular property of the instance (OnInvoke,
  // OnClientInvoke, ...): read it through the engine's __index, which returns
  // the assigned function or nil. Writes recorded through hookmetamethod's
  // __newindex hook are checked first so a script that hooks the write still
  // sees its own value.
  pushEnvTable(L, kCallbacksKey);
  if (g_api->type(L, -1) == kTypeTable) {
    pushGcValue(L, instance, 2);
    g_api->rawget(L, -2);
    if (g_api->type(L, -1) == kTypeTable) {
      g_api->pushlstring(L, key, keyLength);
      g_api->rawget(L, -2);
      if (g_api->type(L, -1) != kTypeNil) return 1;
    }
  }
  g_api->settop(L, top);
  CallbackPropertyRead context{key};
  if (g_api->rawrunprotected) {
    const int status = g_api->rawrunprotected(
        L, reinterpret_cast<void*>(+readCallbackProperty), &context);
    if (status != 0) {
      g_api->settop(L, top);
      g_api->pushnil(L);
      return 1;
    }
  } else {
    g_api->getfield(L, 1, key);
  }
  return 1;
}

int u1GetConnections(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "getconnections: expected an RBXScriptSignal");
  g_api->checkstack(L, 20);
  g_api->createtable(L, 0, 4);
  const int resultIndex = g_api->gettop(L);
  pushEnvTable(L, kConnectionsKey);
  if (g_api->type(L, -1) == kTypeTable) {
    const int tableIndex = g_api->gettop(L);
    if (pushSignalList(L, tableIndex, 1)) {
      const int listIndex = g_api->gettop(L);
      int count = 0;
      g_api->getfield(L, listIndex, "__n");
      if (g_api->type(L, -1) == kTypeNumber && g_api->tonumberx) {
        count = static_cast<int>(g_api->tonumberx(L, -1, nullptr));
      }
      g_api->settop(L, listIndex);
      int out = 0;
      for (int i = 1; i <= count; ++i) {
        g_api->rawgeti(L, listIndex, i);
        if (g_api->type(L, -1) == kTypeTable) {
          g_api->rawseti(L, resultIndex, ++out);
        } else {
          g_api->settop(L, listIndex);
        }
      }
    }
  }
  g_api->settop(L, resultIndex);
  return 1;
}

void fireSignalConnections(State* L, int signalIndex, const std::vector<int>& argIndices) {
  g_api->checkstack(L, 32);
  const int top = g_api->gettop(L);
  pushEnvTable(L, kConnectionsKey);
  if (g_api->type(L, -1) != kTypeTable) {
    g_api->settop(L, top);
    return;
  }
  const int tableIndex = g_api->gettop(L);
  if (!pushSignalList(L, tableIndex, signalIndex)) {
    g_api->settop(L, top);
    return;
  }
  const int listIndex = g_api->gettop(L);
  int count = 0;
  g_api->getfield(L, listIndex, "__n");
  if (g_api->type(L, -1) == kTypeNumber && g_api->tonumberx) {
    count = static_cast<int>(g_api->tonumberx(L, -1, nullptr));
  }
  g_api->settop(L, listIndex);
  for (int i = 1; i <= count; ++i) {
    g_api->rawgeti(L, listIndex, i);
    if (g_api->type(L, -1) != kTypeTable) {
      g_api->settop(L, listIndex);
      continue;
    }
    const int recordIndex = g_api->gettop(L);
    g_api->getfield(L, recordIndex, "Enabled");
    const bool enabled = g_api->toboolean && g_api->toboolean(L, -1) != 0;
    g_api->settop(L, recordIndex);
    if (enabled) {
      g_api->getfield(L, recordIndex, "Function");
      if (g_api->type(L, -1) == kTypeFunction) {
        for (int index : argIndices) g_api->pushvalue(L, index);
        g_api->call(L, static_cast<int>(argIndices.size()), 0);
      } else {
        g_api->settop(L, recordIndex);
      }
      g_api->getfield(L, recordIndex, "Once");
      const bool once = g_api->toboolean && g_api->toboolean(L, -1) != 0;
      g_api->settop(L, recordIndex);
      if (once) {
        g_api->getfield(L, recordIndex, "Disconnect");
        if (g_api->type(L, -1) == kTypeFunction) {
          g_api->call(L, 0, 0);
        } else {
          g_api->settop(L, recordIndex);
        }
      }
    }
    g_api->settop(L, listIndex);
  }
  g_api->settop(L, top);
}

// Pushes game.Players.LocalPlayer and returns its stack index, or 0.
int pushLocalPlayer(State* L) {
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 16);
  g_api->getfield(L, kGlobalsIndex, "game");
  if (g_api->type(L, -1) != kTypeUserdata) {
    g_api->settop(L, top);
    return 0;
  }
  g_api->getfield(L, -1, "GetService");
  if (g_api->type(L, -1) != kTypeFunction) {
    g_api->settop(L, top);
    return 0;
  }
  g_api->pushvalue(L, -2);
  g_api->pushlstring(L, "Players", 7);
  g_api->call(L, 2, 1);
  if (g_api->type(L, -1) != kTypeUserdata) {
    g_api->settop(L, top);
    return 0;
  }
  g_api->getfield(L, -1, "LocalPlayer");
  if (g_api->type(L, -1) != kTypeUserdata) {
    g_api->settop(L, top);
    return 0;
  }
  return g_api->gettop(L);
}

int u1FireSignal(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "firesignal: expected an RBXScriptSignal");
  const int n = g_api->gettop(L);
  std::vector<int> args;
  for (int i = 2; i <= n; ++i) args.push_back(i);
  fireSignalConnections(L, 1, args);
  return 0;
}

int u1FireClickDetector(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "fireclickdetector: expected a ClickDetector");
  const int n = g_api->gettop(L);
  std::string eventName = "MouseClick";
  if (n >= 3 && g_api->type(L, 3) == kTypeString) {
    size_t length = 0;
    const char* name = g_api->tostring(L, 3, &length);
    if (name && length > 0) eventName.assign(name, length);
  }
  g_api->checkstack(L, 24);
  const int top = g_api->gettop(L);
  g_api->getfield(L, 1, eventName.c_str());
  if (g_api->type(L, -1) != kTypeUserdata) {
    g_api->settop(L, top);
    return 0;
  }
  const int signalIndex = g_api->gettop(L);
  std::vector<int> args;
  if (eventName == "MouseClick" || eventName == "RightMouseClick") {
    const int playerIndex = pushLocalPlayer(L);
    if (playerIndex > 0) args.push_back(playerIndex);
  }
  fireSignalConnections(L, signalIndex, args);
  g_api->settop(L, top);
  return 0;
}

int u1FireProximityPrompt(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "fireproximityprompt: expected a ProximityPrompt");
  g_api->checkstack(L, 24);
  const int top = g_api->gettop(L);
  g_api->getfield(L, 1, "Triggered");
  if (g_api->type(L, -1) != kTypeUserdata) {
    g_api->settop(L, top);
    return 0;
  }
  const int signalIndex = g_api->gettop(L);
  std::vector<int> args;
  const int playerIndex = pushLocalPlayer(L);
  if (playerIndex > 0) args.push_back(playerIndex);
  fireSignalConnections(L, signalIndex, args);
  g_api->settop(L, top);
  return 0;
}

constexpr const char* kTeleportQueueFile = "queue_on_teleport.lua";

int u1QueueOnTeleport(State* L) {
  size_t length = 0;
  const char* code = g_api->checklstring(L, 1, &length);
  SandboxFilesystem* filesystem = requireFilesystem(L, "queue_on_teleport");
  if (!filesystem) return 0;
  if (!code || length == 0) return 0;
  std::string existing;
  auto current = filesystem->readFile(kTeleportQueueFile);
  if (current) {
    existing = current.value();
  } else if (current.error().code != kNotFound) {
    return raise(L, "queue_on_teleport: " + current.error().message);
  }
  if (!existing.empty() && existing.back() != '\n') existing.push_back('\n');
  existing.append(code, length);
  existing.push_back('\n');
  auto status = filesystem->writeFile(kTeleportQueueFile, existing, false);
  if (!status) return raise(L, "queue_on_teleport: " + status.error().message);
  return 0;
}

// Suspends the calling thread until tickHttp() resumes it with the HTTP
// response. Plain coroutine.yield (not task.wait, which refuses to be called
// again from the resume continuation of the same thread); tickHttp runs on the
// game's script thread on the next script resumption.
bool yieldForHttp(State* L) {
  if (!g_api->callyieldable) return false;
  g_api->checkstack(L, 8);
  g_api->getfield(L, kGlobalsIndex, "coroutine");
  if (g_api->type(L, -1) != kTypeTable) {
    g_api->settop(L, g_api->gettop(L) - 1);
    return false;
  }
  g_api->getfield(L, -1, "yield");
  g_api->remove(L, -2);
  if (g_api->type(L, -1) != kTypeFunction) {
    g_api->settop(L, g_api->gettop(L) - 1);
    return false;
  }
  g_api->callyieldable(L, 0, 0);
  g_api->settop(L, g_api->gettop(L) - 1);
  return true;
}

int u1HttpContinuation(State* L, int status) {
  (void)status;
  if (!g_env) return 0;
  std::shared_ptr<LuauEnvironment::PendingHttp> pending = g_env->takeCompletedHttp(L);
  if (!pending) return raise(L, "request: HTTP response was lost");
  const bool game = pending->kind == 1;
  if (!pending->ok) {
    const std::string error = pending->error.empty() ? std::string("request failed") : pending->error;
    return raise(L, (game ? std::string("HttpGet: ") : std::string("request: ")) + error);
  }
  if (game) {
    if (pending->status < 200 || pending->status >= 300) {
      return raise(L, "HttpGet: HTTP " + std::to_string(pending->status));
    }
    g_api->pushlstring(L, pending->body.data(), pending->body.size());
    return 1;
  }
  g_api->checkstack(L, 16);
  g_api->createtable(L, 0, 4);
  g_api->pushboolean(L, pending->status >= 200 && pending->status < 300 ? 1 : 0);
  g_api->setfield(L, -2, "Success");
  g_api->pushinteger(L, pending->status);
  g_api->setfield(L, -2, "StatusCode");
  g_api->pushlstring(L, pending->body.data(), pending->body.size());
  g_api->setfield(L, -2, "Body");
  g_api->createtable(L, 0, 0);
  for (const auto& header : pending->headers) {
    g_api->pushlstring(L, header.second.data(), header.second.size());
    g_api->setfield(L, -2, header.first.c_str());
  }
  g_api->setfield(L, -2, "Headers");
  return 1;
}

// DataModel:HttpGet(url) compatibility shim: the 0.751 client has no HttpGet
// on DataModel, so scripts written for executors that expose it (the sUNC
// loadstring URL tests among them) get a real GET through the executor's HTTP
// layer. Returns the response body, raising on transport errors or non-2xx.
int gameHttpRequest(State* L, const char* method) {
  // Called as game:Method(url[, body]) (self at 1) or game.Method(url[, body]).
  const int urlIndex = g_api->type(L, 1) == kTypeString ? 1 : 2;
  size_t length = 0;
  const char* text = g_api->checklstring(L, urlIndex, &length);
  if (!g_env || !g_env->platform().httpRequest) {
    return raise(L, std::string(method) + ": HTTP is not available");
  }
  HttpRequest request;
  request.method = method;
  request.url.assign(text ? text : "", length);
  if (std::strcmp(method, "POST") == 0) {
    const int bodyIndex = urlIndex + 1;
    if (g_api->type(L, bodyIndex) == kTypeString && g_api->tolstring) {
      size_t bodyLength = 0;
      const char* body = g_api->tolstring(L, bodyIndex, &bodyLength);
      if (body) request.body.assign(body, bodyLength);
    }
  }
  if (g_env->startHttpRequest(L, request, 1)) {
    if (yieldForHttp(L)) return 0;
    g_env->finishHttp(L);
  }
  HttpResponse response;
  std::string error;
  if (!g_env->platform().httpRequest(request, response, error)) {
    return raise(L, std::string(method) + ": " + error);
  }
  if (response.status < 200 || response.status >= 300) {
    return raise(L, std::string(method) + ": HTTP " + std::to_string(response.status));
  }
  g_api->pushlstring(L, response.body.data(), response.body.size());
  return 1;
}

int u1GameHttpGet(State* L) { return gameHttpRequest(L, "GET"); }

int u1GameHttpPost(State* L) { return gameHttpRequest(L, "POST"); }

bool namecallIs(const void* namecall, const LuauVm::Layout& l, const char* name, size_t length) {
  const char* data = static_cast<const char*>(namecall) + l.tstringData;
  return readField<uint32_t>(namecall, l.tstringLength) == length &&
         std::memcmp(data, name, length) == 0;
}

bool isGameUserdata(State* L, int index) {
  if (g_api->type(L, index) != kTypeUserdata) return false;
  const char* payload = static_cast<const char*>(g_api->touserdata(L, index));
  if (!payload) return false;
  if (g_gameInstanceObject) return readField<void*>(payload, 0) == g_gameInstanceObject;
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 4);
  g_api->getfield(L, kGlobalsIndex, "game");
  const char* gamePayload = g_api->type(L, -1) == kTypeUserdata
                                ? static_cast<const char*>(g_api->touserdata(L, -1))
                                : nullptr;
  const bool isGame = gamePayload && readField<void*>(payload, 0) == readField<void*>(gamePayload, 0);
  g_api->settop(L, top);
  return isGame;
}

// Instance metatable __namecall shim: intercepts game:HttpGet(...) and
// forwards everything else to the engine's original namecall closure. The VM
// only takes the namecall fastcall for members an instance actually has, so
// `game:HttpGet(url)` is routed here through mt.__namecall. Also serves as
// `old` from a hookmetamethod(game, "__namecall", ...) hook.
int u1InstanceNamecall(State* L) {
  const LuauVm::Layout& l = layout();
  void* namecall = readField<void*>(L, l.stateNamecall);
  if (namecall && g_api->type(L, 1) == kTypeUserdata) {
    if (isGameUserdata(L, 1)) {
      if (namecallIs(namecall, l, "HttpGet", 7) || namecallIs(namecall, l, "HttpGetAsync", 12)) {
        const int nargs = g_api->gettop(L);
        g_api->pushcclosurek(L, u1GameHttpGet, "HttpGet", 0, u1HttpContinuation);
        g_api->insert(L, 1);
        return g_api->callyieldable(L, nargs, -1);
      }
      if (namecallIs(namecall, l, "HttpPost", 8) || namecallIs(namecall, l, "HttpPostAsync", 13)) {
        const int nargs = g_api->gettop(L);
        g_api->pushcclosurek(L, u1GameHttpPost, "HttpPost", 0, u1HttpContinuation);
        g_api->insert(L, 1);
        return g_api->callyieldable(L, nargs, -1);
      }
    }
  }
  if (!g_instanceNamecallOriginalValid) return raise(L, "namecall unavailable");
  const int n = g_api->gettop(L);
  g_api->checkstack(L, 4);
  pushRawTValue(L, g_instanceNamecallOriginalTv);
  g_api->insert(L, 1);
  return g_api->callyieldable(L, n, -1);
}

// Instance metatable __index shim: resolves properties normally and adds the
// DataModel HttpGet member. Also serves as `old` from a
// hookmetamethod(game, "__index", ...) hook.
int u1InstanceIndex(State* L) {
  const int n = g_api->gettop(L);
  g_api->checkstack(L, 8);
  if (n >= 2 && g_api->type(L, 2) == kTypeString) {
    size_t length = 0;
    const char* key = g_api->tostring(L, 2, &length);
    if (key && isGameUserdata(L, 1)) {
      if ((length == 7 && std::memcmp(key, "HttpGet", 7) == 0) ||
          (length == 12 && std::memcmp(key, "HttpGetAsync", 12) == 0)) {
        g_api->pushcclosurek(L, u1GameHttpGet, "HttpGet", 0, u1HttpContinuation);
        return 1;
      }
      if ((length == 8 && std::memcmp(key, "HttpPost", 8) == 0) ||
          (length == 13 && std::memcmp(key, "HttpPostAsync", 13) == 0)) {
        g_api->pushcclosurek(L, u1GameHttpPost, "HttpPost", 0, u1HttpContinuation);
        return 1;
      }
    }
  }
  if (!g_instanceIndexOriginalValid) return raise(L, "index unavailable");
  pushRawTValue(L, g_instanceIndexOriginalTv);
  g_api->insert(L, 1);
  g_api->call(L, n, 1);
  return 1;
}

// Slow-path __newindex wrapper for instance userdata: records callback writes
// and forwards to the engine's property setter (upvalue 1).
int u1InstanceNewindex(State* L) {
  recordCallbackWrite(L);
  const int n = g_api->gettop(L);
  g_api->pushvalue(L, kUpvalue1);
  g_api->insert(L, 1);
  g_api->call(L, n, 0);
  return 0;
}

// Fastcall __newindex handler for instance userdata: records callback writes
// (only when the written value is a function) and hands the write to the
// engine's original handler.
void u1NewindexTrackTrampoline(State* L, void* udata, int atom, uint16_t* cachedslot, int utag) {
  recordCallbackWrite(L);
  if (g_instanceNewindexOriginalFn) {
    reinterpret_cast<DirectNewindexHandler>(g_instanceNewindexOriginalFn)(L, udata, atom,
                                                                           cachedslot, utag);
  }
}

// Wraps the instance metatable's __newindex (slow path) and the direct-access
// __newindex handler (fast VM opcode) so `instance[callback] = fn` writes are
// recorded for getcallbackvalue. The fastcall handler forwards straight to the
// engine's implementation, so a property write costs one extra call and a
// type check, not a Lua-level wrapper.
bool installInstanceTracking(State* L) {
  if (!g_api->getfield || !g_api->call || !g_api->getmetatable || !g_api->rawset ||
      !g_api->pushcclosurek || !g_api->type || !g_api->touserdata) {
    return false;
  }
  const LuauVm::Layout& l = layout();
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 32);
  g_api->getfield(L, kGlobalsIndex, "game");
  if (g_api->type(L, -1) != kTypeUserdata) {
    g_api->settop(L, top);
    return false;
  }
  const int instanceIndex = g_api->gettop(L);
  const char* payload = static_cast<const char*>(g_api->touserdata(L, instanceIndex));
  if (!payload) {
    g_api->settop(L, top);
    return false;
  }
  const uint8_t tag = readField<uint8_t>(payload - l.gcHeaderSize, l.gcObjectTag);
  if (tag != l.instanceUserdataTag) {
    g_api->settop(L, top);
    return false;
  }
  void* g = readField<void*>(L, l.stateGlobal);
  char* entry = g ? static_cast<char*>(g) + l.globalStateUdataDirect +
                        static_cast<uint64_t>(tag) * l.udataDirectStride
                  : nullptr;
  if (!entry) {
    g_api->settop(L, top);
    return false;
  }
  void* originalHandler = readField<void*>(entry, l.udataDirectNewindex);
  void* originalClosure = readField<void*>(entry + l.udataDirectNewindexTm, 0);
  if (!originalHandler || !originalClosure ||
      readField<uint8_t>(originalClosure, l.closureIsC) == 0) {
    g_api->settop(L, top);
    return false;
  }
  g_instanceNewindexOriginalFn = originalHandler;
  // Slow path: metatable __newindex wrapper (instance metatables are readonly).
  pushRawTValue(L, entry + l.udataDirectNewindexTm);
  g_api->pushcclosurek(L, u1InstanceNewindex, "__unitedone_instance_newindex", 1, nullptr);
  const int wrapperIndex = g_api->gettop(L);
  if (g_api->getmetatable(L, instanceIndex)) {
    const int mtIndex = g_api->gettop(L);
    const bool readonly =
        g_api->getreadonly && g_api->setreadonly && g_api->getreadonly(L, mtIndex) != 0;
    if (readonly) g_api->setreadonly(L, mtIndex, 0);
    g_api->pushlstring(L, "__newindex", 10);
    g_api->pushvalue(L, wrapperIndex);
    g_api->rawset(L, mtIndex);
    if (readonly) g_api->setreadonly(L, mtIndex, 1);
    g_api->settop(L, wrapperIndex);
  }
  writeField<void*>(entry, l.udataDirectNewindex,
                    reinterpret_cast<void*>(u1NewindexTrackTrampoline));
  g_api->settop(L, top);
  return true;
}

// Wraps the instance metatable's __index and __namecall with forwarding shims
// that add the DataModel HttpGet member. The direct-access fastcall handlers
// stay untouched so ordinary property access and method calls keep using the
// engine implementations.
bool installInstanceIndexTracking(State* L) {
  if (!g_api->getfield || !g_api->call || !g_api->getmetatable || !g_api->rawset ||
      !g_api->pushcclosurek) {
    return false;
  }
  const LuauVm::Layout& l = layout();
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 32);
  g_api->getfield(L, kGlobalsIndex, "game");
  if (g_api->type(L, -1) != kTypeUserdata) {
    g_api->settop(L, top);
    return false;
  }
  const int instanceIndex = g_api->gettop(L);
  const char* payload = static_cast<const char*>(g_api->touserdata(L, instanceIndex));
  if (!payload) {
    g_api->settop(L, top);
    return false;
  }
  const uint8_t tag = readField<uint8_t>(payload - l.gcHeaderSize, l.gcObjectTag);
  if (tag != l.instanceUserdataTag) {
    g_api->settop(L, top);
    return false;
  }
  g_gameInstanceObject = readField<void*>(payload, 0);
  void* g = readField<void*>(L, l.stateGlobal);
  char* entry = g ? static_cast<char*>(g) + l.globalStateUdataDirect +
                        static_cast<uint64_t>(tag) * l.udataDirectStride
                  : nullptr;
  if (!entry) {
    g_api->settop(L, top);
    return false;
  }
  std::memcpy(g_instanceIndexOriginalTv, entry + l.udataDirectIndexTm, l.tvalueSize);
  g_instanceIndexOriginalValid = true;
  std::memcpy(g_instanceNamecallOriginalTv, entry + l.udataDirectNamecallTm, l.tvalueSize);
  g_instanceNamecallOriginalValid = true;
  if (g_api->getmetatable(L, instanceIndex)) {
    const int mtIndex = g_api->gettop(L);
    const bool readonly =
        g_api->getreadonly && g_api->setreadonly && g_api->getreadonly(L, mtIndex) != 0;
    if (readonly) g_api->setreadonly(L, mtIndex, 0);
    // Keep the engine's original closures reachable from the metatable so the
    // GC does not collect them while the shims forward through the captured
    // TValue copies.
    g_api->pushlstring(L, "__unitedone_orig_index", 22);
    pushRawTValue(L, entry + l.udataDirectIndexTm);
    g_api->rawset(L, mtIndex);
    g_api->pushlstring(L, "__unitedone_orig_namecall", 25);
    pushRawTValue(L, entry + l.udataDirectNamecallTm);
    g_api->rawset(L, mtIndex);
    g_api->pushcclosurek(L, u1InstanceIndex, "__unitedone_instance_index", 0, nullptr);
    const int indexClosure = g_api->gettop(L);
    g_api->pushlstring(L, "__index", 7);
    g_api->pushvalue(L, indexClosure);
    g_api->rawset(L, mtIndex);
    g_api->pushcclosurek(L, u1InstanceNamecall, "__unitedone_instance_namecall", 0, u1ForwardCont);
    const int namecallClosure = g_api->gettop(L);
    g_api->pushlstring(L, "__namecall", 10);
    g_api->pushvalue(L, namecallClosure);
    g_api->rawset(L, mtIndex);
    if (readonly) g_api->setreadonly(L, mtIndex, 1);
    // The cached metamethod TValues become the same shim closures (kept alive
    // by the metatable), so hookmetamethod's `old` keeps resolving HttpGet and
    // forwarding the rest to the engine.
    g_api->pushvalue(L, indexClosure);
    char* topPtr = readField<char*>(L, l.stateTop);
    std::memcpy(entry + l.udataDirectIndexTm, topPtr - l.tvalueSize, l.tvalueSize);
    g_api->settop(L, indexClosure);
    g_api->pushvalue(L, namecallClosure);
    topPtr = readField<char*>(L, l.stateTop);
    std::memcpy(entry + l.udataDirectNamecallTm, topPtr - l.tvalueSize, l.tvalueSize);
    g_api->settop(L, mtIndex);
  }
  g_api->settop(L, top);
  return true;
}

// Wraps the RBXScriptSignal metatable's __index so Connect/Once/ConnectParallel
// results are tracked. Signals have no direct-access entry (tag 51), so both
// `sig:Connect(fn)` (namecall) and `sig.Connect` resolve through __index.
bool installSignalTracking(State* L) {
  if (!g_api->getfield || !g_api->call || !g_api->getmetatable || !g_api->rawset ||
      !g_api->pushcclosurek) {
    return false;
  }
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 32);
  // Any existing signal works: every RBXScriptSignal shares one metatable.
  g_api->getfield(L, kGlobalsIndex, "game");
  if (g_api->type(L, -1) != kTypeUserdata) {
    g_api->settop(L, top);
    return false;
  }
  g_api->getfield(L, -1, "Changed");
  if (g_api->type(L, -1) != kTypeUserdata) {
    g_api->settop(L, top);
    return false;
  }
  const int signalIndex = g_api->gettop(L);
  if (!g_api->getmetatable(L, signalIndex)) {
    g_api->settop(L, top);
    return false;
  }
  const int mtIndex = g_api->gettop(L);
  g_api->getfield(L, mtIndex, "__index");
  if (g_api->type(L, -1) != kTypeFunction) {
    g_api->settop(L, top);
    return false;
  }
  g_api->pushcclosurek(L, u1SignalIndex, "__unitedone_signal_index", 1, nullptr);
  const int wrapperIndex = g_api->gettop(L);
  const bool readonly =
      g_api->getreadonly && g_api->setreadonly && g_api->getreadonly(L, mtIndex) != 0;
  if (readonly) g_api->setreadonly(L, mtIndex, 0);
  g_api->pushlstring(L, "__index", 7);
  g_api->pushvalue(L, wrapperIndex);
  g_api->rawset(L, mtIndex);
  if (readonly) g_api->setreadonly(L, mtIndex, 1);
  g_api->settop(L, top);
  return true;
}


// ------------------------------------------------ drawing and websockets --

constexpr const char* kDrawingsKey = "__unitedone_drawings";
constexpr const char* kWebSocketsKey = "__unitedone_websockets";

int g_nextDrawingId = 0;

enum DrawingKind {
  kDrawBoolean = 0,
  kDrawNumber = 1,
  kDrawColor = 2,
  kDrawVector2 = 3,
  kDrawString = 4,
};

struct DrawingProp {
  const char* name;
  int kind;
};

// Property tables per drawing type (the properties real executors expose).
const DrawingProp kSquareProps[] = {{"Visible", kDrawBoolean},   {"Color", kDrawColor},
                                    {"Position", kDrawVector2},  {"Size", kDrawVector2},
                                    {"Thickness", kDrawNumber},  {"Transparency", kDrawNumber},
                                    {"ZIndex", kDrawNumber},     {"Filled", kDrawBoolean}};
const DrawingProp kLineProps[] = {{"Visible", kDrawBoolean},  {"Color", kDrawColor},
                                  {"From", kDrawVector2},     {"To", kDrawVector2},
                                  {"Thickness", kDrawNumber}, {"Transparency", kDrawNumber},
                                  {"ZIndex", kDrawNumber}};
const DrawingProp kCircleProps[] = {{"Visible", kDrawBoolean},  {"Color", kDrawColor},
                                    {"Position", kDrawVector2}, {"Radius", kDrawNumber},
                                    {"Thickness", kDrawNumber}, {"Transparency", kDrawNumber},
                                    {"ZIndex", kDrawNumber},    {"Filled", kDrawBoolean}};
const DrawingProp kTextProps[] = {{"Visible", kDrawBoolean},     {"Color", kDrawColor},
                                  {"Position", kDrawVector2},    {"Size", kDrawNumber},
                                  {"Text", kDrawString},         {"Font", kDrawNumber},
                                  {"Transparency", kDrawNumber}, {"ZIndex", kDrawNumber},
                                  {"Center", kDrawBoolean},      {"Outline", kDrawBoolean},
                                  {"OutlineColor", kDrawColor}};
const DrawingProp kImageProps[] = {{"Visible", kDrawBoolean},  {"Color", kDrawColor},
                                   {"Position", kDrawVector2}, {"Size", kDrawVector2},
                                   {"Data", kDrawString},      {"Transparency", kDrawNumber},
                                   {"ZIndex", kDrawNumber}};
const DrawingProp kTriangleProps[] = {{"Visible", kDrawBoolean},  {"Color", kDrawColor},
                                      {"PointA", kDrawVector2},   {"PointB", kDrawVector2},
                                      {"PointC", kDrawVector2},   {"Thickness", kDrawNumber},
                                      {"Transparency", kDrawNumber}, {"ZIndex", kDrawNumber},
                                      {"Filled", kDrawBoolean}};
const DrawingProp kQuadProps[] = {{"Visible", kDrawBoolean},  {"Color", kDrawColor},
                                  {"PointA", kDrawVector2},   {"PointB", kDrawVector2},
                                  {"PointC", kDrawVector2},   {"PointD", kDrawVector2},
                                  {"Thickness", kDrawNumber}, {"Transparency", kDrawNumber},
                                  {"ZIndex", kDrawNumber},    {"Filled", kDrawBoolean}};

const DrawingProp* drawingProps(const std::string& type, size_t* count) {
  if (type == "Square") {
    *count = sizeof(kSquareProps) / sizeof(kSquareProps[0]);
    return kSquareProps;
  }
  if (type == "Line") {
    *count = sizeof(kLineProps) / sizeof(kLineProps[0]);
    return kLineProps;
  }
  if (type == "Circle") {
    *count = sizeof(kCircleProps) / sizeof(kCircleProps[0]);
    return kCircleProps;
  }
  if (type == "Text") {
    *count = sizeof(kTextProps) / sizeof(kTextProps[0]);
    return kTextProps;
  }
  if (type == "Image") {
    *count = sizeof(kImageProps) / sizeof(kImageProps[0]);
    return kImageProps;
  }
  if (type == "Triangle") {
    *count = sizeof(kTriangleProps) / sizeof(kTriangleProps[0]);
    return kTriangleProps;
  }
  if (type == "Quad") {
    *count = sizeof(kQuadProps) / sizeof(kQuadProps[0]);
    return kQuadProps;
  }
  return nullptr;
}

int drawingPropKind(const std::string& type, const std::string& name) {
  size_t count = 0;
  const DrawingProp* props = drawingProps(type, &count);
  if (!props) return -1;
  for (size_t i = 0; i < count; ++i) {
    if (name == props[i].name) return props[i].kind;
  }
  return -1;
}

std::string formatNumber(double value) {
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), "%.6g", value);
  return std::string(buffer);
}

// Encodes a drawing property value as text for the platform renderer:
// booleans "1"/"0", numbers as decimal, Color3 "r,g,b", Vector2 "x,y", strings
// verbatim.
bool encodeDrawingValue(State* L, int index, int kind, std::string* out) {
  const int top = g_api->gettop(L);
  if (index < 0) index = top + index + 1;
  g_api->checkstack(L, 8);
  bool ok = false;
  switch (kind) {
    case kDrawBoolean:
      if (g_api->type(L, index) == kTypeBoolean) {
        *out = g_api->toboolean && g_api->toboolean(L, index) != 0 ? "1" : "0";
        ok = true;
      }
      break;
    case kDrawNumber:
      if (g_api->type(L, index) == kTypeNumber) {
        int success = 0;
        const double value = g_api->tonumberx ? g_api->tonumberx(L, index, &success) : 0.0;
        if (success) {
          *out = formatNumber(value);
          ok = true;
        }
      }
      break;
    case kDrawColor: {
      if (g_api->type(L, index) != kTypeUserdata) break;
      g_api->getfield(L, index, "R");
      int okR = 0;
      int okG = 0;
      int okB = 0;
      const double r = g_api->tonumberx ? g_api->tonumberx(L, -1, &okR) : 0.0;
      g_api->getfield(L, index, "G");
      const double g = g_api->tonumberx ? g_api->tonumberx(L, -1, &okG) : 0.0;
      g_api->getfield(L, index, "B");
      const double b = g_api->tonumberx ? g_api->tonumberx(L, -1, &okB) : 0.0;
      g_api->settop(L, top);
      if (okR && okG && okB) {
        *out = formatNumber(r) + "," + formatNumber(g) + "," + formatNumber(b);
        ok = true;
      }
      break;
    }
    case kDrawVector2: {
      if (g_api->type(L, index) != kTypeUserdata) break;
      g_api->getfield(L, index, "X");
      int okX = 0;
      int okY = 0;
      const double x = g_api->tonumberx ? g_api->tonumberx(L, -1, &okX) : 0.0;
      g_api->getfield(L, index, "Y");
      const double y = g_api->tonumberx ? g_api->tonumberx(L, -1, &okY) : 0.0;
      g_api->settop(L, top);
      if (okX && okY) {
        *out = formatNumber(x) + "," + formatNumber(y);
        ok = true;
      }
      break;
    }
    case kDrawString: {
      if (g_api->type(L, index) != kTypeString) break;
      size_t length = 0;
      const char* text = g_api->tostring(L, index, &length);
      out->assign(text ? text : "", length);
      ok = true;
      break;
    }
    default:
      break;
  }
  g_api->settop(L, top);
  return ok;
}

const char* drawingKindName(int kind) {
  switch (kind) {
    case kDrawBoolean: return "boolean";
    case kDrawNumber: return "number";
    case kDrawColor: return "Color3";
    case kDrawVector2: return "Vector2";
    case kDrawString: return "string";
    default: return "value";
  }
}

// Pushes drawings[obj] (the property table of a render object).
bool pushDrawingProps(State* L, int objIndex) {
  const int top = g_api->gettop(L);
  pushEnvTable(L, kDrawingsKey);
  if (g_api->type(L, -1) != kTypeTable) {
    g_api->settop(L, top);
    return false;
  }
  g_api->pushvalue(L, objIndex);
  g_api->rawget(L, -2);
  g_api->remove(L, -2);
  if (g_api->type(L, -1) != kTypeTable) {
    g_api->settop(L, top);
    return false;
  }
  return true;
}

std::string drawingStringField(State* L, int tableIndex, const char* key) {
  const int top = g_api->gettop(L);
  g_api->getfield(L, tableIndex, key);
  std::string value;
  if (g_api->type(L, -1) == kTypeString) {
    size_t length = 0;
    const char* text = g_api->tostring(L, -1, &length);
    value.assign(text ? text : "", length);
  }
  g_api->settop(L, top);
  return value;
}

int drawingIdField(State* L, int tableIndex) {
  const int top = g_api->gettop(L);
  g_api->getfield(L, tableIndex, "__id");
  int id = 0;
  if (g_api->type(L, -1) == kTypeNumber && g_api->tonumberx) {
    id = static_cast<int>(g_api->tonumberx(L, -1, nullptr));
  }
  g_api->settop(L, top);
  return id;
}

void pushColor3(State* L, double r, double g, double b) {
  const int top = g_api->gettop(L);
  g_api->getfield(L, kGlobalsIndex, "Color3");
  if (g_api->type(L, -1) == kTypeTable) {
    g_api->getfield(L, -1, "new");
    if (g_api->type(L, -1) == kTypeFunction) {
      g_api->pushnumber(L, r);
      g_api->pushnumber(L, g);
      g_api->pushnumber(L, b);
      g_api->call(L, 3, 1);
      g_api->remove(L, top + 1);
      return;
    }
  }
  g_api->settop(L, top);
  g_api->pushnil(L);
}

void pushVector2(State* L, double x, double y) {
  const int top = g_api->gettop(L);
  g_api->getfield(L, kGlobalsIndex, "Vector2");
  if (g_api->type(L, -1) == kTypeTable) {
    g_api->getfield(L, -1, "new");
    if (g_api->type(L, -1) == kTypeFunction) {
      g_api->pushnumber(L, x);
      g_api->pushnumber(L, y);
      g_api->call(L, 2, 1);
      g_api->remove(L, top + 1);
      return;
    }
  }
  g_api->settop(L, top);
  g_api->pushnil(L);
}

int u1DrawingDestroy(State* L);

int u1DrawingIndex(State* L) {
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 8);
  if (g_api->type(L, 2) == kTypeString) {
    size_t length = 0;
    const char* key = g_api->tostring(L, 2, &length);
    if (key && ((length == 7 && std::memcmp(key, "Destroy", 7) == 0) ||
                (length == 6 && std::memcmp(key, "Remove", 6) == 0))) {
      g_api->pushcclosurek(L, u1DrawingDestroy, "Destroy", 0, nullptr);
      return 1;
    }
  }
  if (!pushDrawingProps(L, 1)) {
    g_api->settop(L, top);
    g_api->pushnil(L);
    return 1;
  }
  if (g_api->type(L, 2) == kTypeString) {
    size_t length = 0;
    const char* key = g_api->tostring(L, 2, &length);
    if (key && length >= 2 && key[0] == '_' && key[1] == '_') {
      g_api->settop(L, top);
      g_api->pushnil(L);
      return 1;
    }
  }
  g_api->pushvalue(L, 2);
  g_api->rawget(L, -2);
  return 1;
}

int u1DrawingNewindex(State* L) {
  if (g_api->type(L, 1) != kTypeTable) return raise(L, "drawing: expected a render object");
  size_t keyLength = 0;
  const char* keyText = g_api->checklstring(L, 2, &keyLength);
  const std::string key(keyText ? keyText : "", keyLength);
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 12);
  if (!pushDrawingProps(L, 1)) return raise(L, "drawing: this render object was destroyed");
  const int propsIndex = g_api->gettop(L);
  const std::string type = drawingStringField(L, propsIndex, "__type");
  const int kind = drawingPropKind(type, key);
  if (kind < 0) {
    return raise(L, key + " is not a valid property of a " + type + " drawing");
  }
  std::string encoded;
  if (!encodeDrawingValue(L, 3, kind, &encoded)) {
    return raise(L, key + ": expected a " + drawingKindName(kind) + " value");
  }
  g_api->pushlstring(L, key.data(), key.size());
  g_api->pushvalue(L, 3);
  g_api->rawset(L, propsIndex);
  const int id = drawingIdField(L, propsIndex);
  g_api->settop(L, top);
  if (id > 0 && g_env && g_env->platform().drawUpdate) {
    g_env->platform().drawUpdate(id, key, encoded);
  }
  return 0;
}

int u1DrawingDestroy(State* L) {
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 8);
  if (g_api->type(L, 1) != kTypeTable) return 0;
  if (!pushDrawingProps(L, 1)) return 0;
  const int propsIndex = g_api->gettop(L);
  const int id = drawingIdField(L, propsIndex);
  g_api->settop(L, top);
  pushEnvTable(L, kDrawingsKey);
  if (g_api->type(L, -1) == kTypeTable) {
    g_api->pushvalue(L, 1);
    g_api->pushnil(L);
    g_api->rawset(L, top + 1);
  }
  g_api->settop(L, top);
  if (id > 0 && g_env && g_env->platform().drawDestroy) g_env->platform().drawDestroy(id);
  return 0;
}

int u1DrawingNew(State* L) {
  if (g_api->type(L, 1) != kTypeString) return raise(L, "Drawing.new: expected a type name");
  size_t length = 0;
  const char* text = g_api->tostring(L, 1, &length);
  const std::string type(text ? text : "", length);
  size_t propCount = 0;
  const DrawingProp* specs = drawingProps(type, &propCount);
  if (!specs) return raise(L, "Drawing.new: " + type + " is not a valid drawing type");
  if (!g_env || !g_env->platform().drawCreate) {
    return raise(L, "Drawing.new: the renderer is not available");
  }
  g_api->checkstack(L, 32);
  const int id = ++g_nextDrawingId;
  g_api->createtable(L, 0, 12);
  const int propsIndex = g_api->gettop(L);
  g_api->pushnumber(L, static_cast<double>(id));
  g_api->setfield(L, propsIndex, "__id");
  g_api->pushlstring(L, type.data(), type.size());
  g_api->setfield(L, propsIndex, "__type");
  for (size_t i = 0; i < propCount; ++i) {
    const std::string name = specs[i].name;
    g_api->pushlstring(L, name.data(), name.size());
    switch (specs[i].kind) {
      case kDrawBoolean:
        g_api->pushboolean(L, (name == "Visible" || name == "Filled") ? 1 : 0);
        break;
      case kDrawNumber: {
        double value = 0.0;
        if (name == "ZIndex") value = 1;
        else if (name == "Thickness") value = 1;
        else if (name == "Transparency") value = 0;
        else if (name == "Radius") value = 50;
        else if (name == "Size") value = 14;
        else if (name == "Font") value = 0;
        g_api->pushnumber(L, value);
        break;
      }
      case kDrawColor:
        if (name == "OutlineColor") {
          pushColor3(L, 0, 0, 0);
        } else {
          pushColor3(L, 1, 1, 1);
        }
        break;
      case kDrawVector2:
        if (name == "Size") {
          pushVector2(L, 100, 100);
        } else if (name == "To") {
          pushVector2(L, 100, 100);
        } else if (name == "PointA" || name == "PointB" || name == "PointC" || name == "PointD") {
          pushVector2(L, 100, 100);
        } else {
          pushVector2(L, 0, 0);
        }
        break;
      case kDrawString:
        g_api->pushlstring(L, "", 0);
        break;
      default:
        g_api->pushnil(L);
        break;
    }
    g_api->rawset(L, propsIndex);
  }
  g_api->createtable(L, 0, 2);
  const int mtIndex = g_api->gettop(L);
  g_api->pushcclosurek(L, u1DrawingIndex, "__index", 0, nullptr);
  g_api->setfield(L, mtIndex, "__index");
  g_api->pushcclosurek(L, u1DrawingNewindex, "__newindex", 0, nullptr);
  g_api->setfield(L, mtIndex, "__newindex");
  g_api->createtable(L, 0, 4);
  const int objIndex = g_api->gettop(L);
  g_api->pushvalue(L, mtIndex);
  g_api->setmetatable(L, objIndex);
  // drawings[obj] = props
  pushEnvTable(L, kDrawingsKey);
  if (g_api->type(L, -1) == kTypeTable) {
    g_api->pushvalue(L, objIndex);
    g_api->pushvalue(L, propsIndex);
    g_api->rawset(L, -3);
  }
  g_api->settop(L, objIndex);
  g_env->platform().drawCreate(id, type);
  if (g_env->platform().drawUpdate) {
    for (size_t i = 0; i < propCount; ++i) {
      const std::string name = specs[i].name;
      g_api->getfield(L, propsIndex, name.c_str());
      std::string encoded;
      if (encodeDrawingValue(L, -1, specs[i].kind, &encoded)) {
        g_env->platform().drawUpdate(id, name, encoded);
      }
      g_api->settop(L, objIndex);
    }
  }
  g_api->settop(L, objIndex);
  return 1;
}

int u1IsRenderObj(State* L) {
  const int top = g_api->gettop(L);
  bool isRender = false;
  if (g_api->type(L, 1) == kTypeTable) {
    g_api->checkstack(L, 4);
    if (pushDrawingProps(L, 1)) isRender = true;
  }
  g_api->settop(L, top);
  g_api->pushboolean(L, isRender ? 1 : 0);
  return 1;
}

int u1GetRenderProperty(State* L) {
  g_api->checkstack(L, 8);
  if (!pushDrawingProps(L, 1)) return raise(L, "getrenderproperty: expected a render object");
  const int propsIndex = g_api->gettop(L);
  size_t length = 0;
  const char* key = g_api->checklstring(L, 2, &length);
  g_api->pushlstring(L, key ? key : "", length);
  g_api->rawget(L, propsIndex);
  return 1;
}

int u1SetRenderProperty(State* L) {
  if (g_api->type(L, 1) != kTypeTable) return raise(L, "setrenderproperty: expected a render object");
  g_api->checktype(L, 2, kTypeString);
  return u1DrawingNewindex(L);
}

int u1ClearDrawCache(State* L) {
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 8);
  pushEnvTable(L, kDrawingsKey);
  if (g_api->type(L, -1) == kTypeTable) {
    const int tableIndex = g_api->gettop(L);
    std::vector<int> ids;
    g_api->pushnil(L);
    while (g_api->next(L, tableIndex) != 0) {
      if (g_api->type(L, -1) == kTypeTable) {
        const int id = drawingIdField(L, g_api->gettop(L));
        if (id > 0) ids.push_back(id);
      }
      g_api->pushvalue(L, tableIndex + 1);
      g_api->pushnil(L);
      g_api->rawset(L, tableIndex);
      g_api->settop(L, tableIndex + 1);
    }
    g_api->settop(L, tableIndex);
    for (int id : ids) {
      if (g_env && g_env->platform().drawDestroy) g_env->platform().drawDestroy(id);
    }
  }
  g_api->settop(L, top);
  return 0;
}

int u1WebSocketSend(State* L) {
  const int top = g_api->gettop(L);
  const int n = top;
  int dataIndex = 0;
  for (int i = 1; i <= n; ++i) {
    if (g_api->type(L, i) == kTypeString) {
      dataIndex = i;
      break;
    }
  }
  if (dataIndex == 0) return raise(L, "WebSocket:Send: expected a string");
  int id = 0;
  if (g_api->type(L, kUpvalue1) == kTypeNumber && g_api->tonumberx) {
    id = static_cast<int>(g_api->tonumberx(L, kUpvalue1, nullptr));
  }
  if (id <= 0 || !g_env || !g_env->platform().webSocketSend) {
    return raise(L, "WebSocket:Send: the socket is closed");
  }
  size_t length = 0;
  const char* data = g_api->tostring(L, dataIndex, &length);
  const bool ok = g_env->platform().webSocketSend(id, std::string_view(data ? data : "", length));
  if (!ok) return raise(L, "WebSocket:Send: the message could not be sent");
  g_api->pushboolean(L, 1);
  return 1;
}

int u1WebSocketClose(State* L) {
  int id = 0;
  if (g_api->type(L, kUpvalue1) == kTypeNumber && g_api->tonumberx) {
    id = static_cast<int>(g_api->tonumberx(L, kUpvalue1, nullptr));
  }
  if (id > 0 && g_env && g_env->platform().webSocketClose) g_env->platform().webSocketClose(id);
  return 0;
}

int u1WebSocketConnect(State* L) {
  size_t length = 0;
  const char* text = g_api->checklstring(L, 1, &length);
  const std::string url(text ? text : "", length);
  if (!g_env || !g_env->platform().webSocketOpen) {
    return raise(L, "WebSocket.connect: WebSocket is not available");
  }
  std::string error;
  const int id = g_env->platform().webSocketOpen(url, error);
  if (id <= 0) {
    return raise(L, "WebSocket.connect: " + (error.empty() ? std::string("connection failed") : error));
  }
  g_api->checkstack(L, 16);
  g_api->createtable(L, 0, 6);
  const int wsIndex = g_api->gettop(L);
  g_api->pushnumber(L, static_cast<double>(id));
  g_api->pushcclosurek(L, u1WebSocketSend, "Send", 1, nullptr);
  g_api->setfield(L, wsIndex, "Send");
  g_api->pushnumber(L, static_cast<double>(id));
  g_api->pushcclosurek(L, u1WebSocketClose, "Close", 1, nullptr);
  g_api->setfield(L, wsIndex, "Close");
  g_api->createtable(L, 0, 0);
  g_api->setfield(L, wsIndex, "OnMessage");
  g_api->createtable(L, 0, 0);
  g_api->setfield(L, wsIndex, "OnClose");
  pushEnvTable(L, kWebSocketsKey);
  if (g_api->type(L, -1) == kTypeTable) {
    g_api->pushnumber(L, static_cast<double>(id));
    g_api->pushvalue(L, wsIndex);
    g_api->rawset(L, -3);
  }
  g_api->settop(L, wsIndex);
  return 1;
}

struct ProtectedCallRequest {
  int nargs = 0;
  int nresults = 0;
};

void protectedCallThunk(State* L, void* ud) {
  auto* request = static_cast<ProtectedCallRequest*>(ud);
  g_api->call(L, request->nargs, request->nresults);
}

// Calls the function at the top of the stack (after its arguments) with error
// protection; returns false when the call raised.
bool protectedCall(State* L, int nargs, int nresults) {
  if (g_api->pcall) return g_api->pcall(L, nargs, nresults, 0) == 0;
  if (g_api->rawrunprotected) {
    ProtectedCallRequest request{nargs, nresults};
    using RawRunProtected = int (*)(State*, void (*)(State*, void*), void*);
    auto run = reinterpret_cast<RawRunProtected>(g_api->rawrunprotected);
    return run(L, protectedCallThunk, &request) == 0;
  }
  return false;
}

// ------------------------------------------------------------------ hooks --

// Calls the hook registered as `id` with the arguments currently on the stack.

int callHookRecord(State* L, int id) {
  if (!g_hooksTable) return raise(L, "hookfunction: the hook registry is not initialized");
  const int nargs = g_api->gettop(L);
  g_api->checkstack(L, 6);
  pushGcValue(L, g_hooksTable, kTypeTable);
  g_api->rawgeti(L, -1, id);
  g_api->remove(L, -2);
  g_api->rawgeti(L, -1, 1);
  g_api->remove(L, -2);
  g_api->insert(L, 1);
  const int r = g_api->callyieldable(L, nargs, -1);
  return r;
}

int u1HookTrampoline(State* L) {
  const LuauVm::Layout& l = layout();
  char* ci = readField<char*>(L, l.stateCi);
  char* func = ci ? readField<char*>(ci, l.callInfoFunc) : nullptr;
  void* closure = func ? readField<void*>(func, 0) : nullptr;
  auto it = closure ? g_hooks.find(closure) : g_hooks.end();
  if (it == g_hooks.end()) {
    return raise(L, "hookfunction: the hook trampoline has no hook record");
  }
  return callHookRecord(L, it->second.id);
}

// Dispatcher called by the compiled trampoline proto that hooked Lua closures
// run instead of their original body. The hooked closure is the function of
// the calling Lua frame (the dispatcher's own frame is the top one).
int u1HookDispatch(State* L) {
  const LuauVm::Layout& l = layout();
  char* ci = readField<char*>(L, l.stateCi);
  char* baseCi = readField<char*>(L, l.stateBaseCi);
  char* prev = ci && baseCi && ci > baseCi ? ci - l.callInfoSize : nullptr;
  char* func = prev ? readField<char*>(prev, l.callInfoFunc) : nullptr;
  void* closure = func ? readField<void*>(func, 0) : nullptr;
  auto it = closure ? g_hooks.find(closure) : g_hooks.end();
  if (it == g_hooks.end()) return raise(L, "hookfunction: no hook is registered for the caller");
  return callHookRecord(L, it->second.id);
}

// Returns a Proto that forwards `...` to the hook dispatcher and captures
// exactly `nups` upvalues, so a hooked Lua closure keeps its original GC
// object size and upvalue layout. Protos are compiled once per upvalue count
// and anchored in the executor environment table.
std::string g_hookTrampolineError;

// Pushes the executor environment table (getgenv()). The C API globals index
// is the engine globals table, which holds the executor env under kGenvKey.
bool pushExecutorEnvTable(State* L) {
  if (!g_api->getfield || !g_api->type || !g_api->settop || !g_api->gettop) return false;
  g_api->getfield(L, kGlobalsIndex, kGenvKey);
  if (g_api->type(L, -1) == kTypeTable) return true;
  g_api->settop(L, g_api->gettop(L) - 1);
  return false;
}

void* hookTrampolineProto(State* L, int nups) {
  const LuauVm::Layout& l = layout();
  g_hookTrampolineError.clear();
  if (!g_env || !g_api->load || !g_api->getfield || !g_api->rawgeti || !g_api->createtable ||
      !g_api->topointer || !g_api->type) {
    g_hookTrampolineError = "api missing";
    return nullptr;
  }
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 16);
  if (!pushExecutorEnvTable(L)) {
    g_hookTrampolineError = "executor environment missing";
    return nullptr;
  }
  g_api->getfield(L, -1, kHookTrampolinesKey);
  if (g_api->type(L, -1) != kTypeTable) g_hookTrampolineError = "cache table missing";
  if (g_api->type(L, -1) == kTypeTable) {
    g_api->rawgeti(L, -1, nups);
    if (g_api->type(L, -1) == kTypeFunction) {
      void* closure = const_cast<void*>(g_api->topointer(L, -1));
      void* proto = closure ? readField<void*>(closure, l.closureProto) : nullptr;
      void* children = proto ? readField<void*>(proto, l.protoProtos) : nullptr;
      void* child = children ? readField<void*>(children, 0) : nullptr;
      if (child && readField<uint8_t>(child, l.protoNups) == static_cast<uint8_t>(nups)) {
        g_api->settop(L, top);
        return child;
      }
    }
  }
  g_api->settop(L, top);
  std::string source;
  std::string names;
  for (int i = 1; i <= nups; ++i) {
    source += "local u" + std::to_string(i) + "\n";
    if (i > 1) names += ", ";
    names += "u" + std::to_string(i);
  }
  source += "return function(...)\n";
  source += "  local u1d = " + std::string(kHookDispatchKey) + "\n";
  // The upvalues are only read here, never written: a hooked closure can
  // capture an upvalue by value (a plain TValue) or by reference (an UpVal),
  // and a write through a by-value capture is not representable in the VM.
  if (nups > 0) source += "  if not u1d then return " + names + " end\n";
  source += "  return u1d(...)\nend\n";
  LuauCompileResult compiled = compileLuauSource(source, 0, 0);
  if (!compiled.ok) {
    g_hookTrampolineError = "compile failed: " + compiled.error;
    return nullptr;
  }
  std::string chunk = std::move(compiled.bytecode);
  if (g_env->opcodeMap() && g_env->opcodeMap()->valid()) {
    auto encoded = encodeBytecodeForBuild(chunk, *g_env->opcodeMap());
    if (!encoded) {
      g_hookTrampolineError = "opcode encoding failed";
      return nullptr;
    }
    chunk = std::move(*encoded);
  }
  const int base = g_api->gettop(L);
  if (!pushExecutorEnvTable(L)) {
    g_hookTrampolineError = "executor environment missing";
    return nullptr;
  }
  g_api->getfield(L, -1, kHookTrampolinesKey);
  if (g_api->type(L, -1) != kTypeTable) {
    g_api->settop(L, base);
    g_hookTrampolineError = "cache table missing";
    return nullptr;
  }
  const int loadStatus = g_api->load(L, "=unitedone_hook", chunk.data(), chunk.size(), 0);
  if (loadStatus != 0) {
    std::string message = "load failed: ";
    if (g_api->tolstring) {
      const char* text = g_api->tolstring(L, -1, nullptr);
      if (text) message += text;
    }
    g_api->settop(L, base);
    g_hookTrampolineError = message;
    return nullptr;
  }
  void* chunkClosure = const_cast<void*>(g_api->topointer(L, -1));
  void* proto = chunkClosure ? readField<void*>(chunkClosure, l.closureProto) : nullptr;
  void* children = proto ? readField<void*>(proto, l.protoProtos) : nullptr;
  void* child = children ? readField<void*>(children, 0) : nullptr;
  if (!child || readField<uint8_t>(child, l.protoNups) != static_cast<uint8_t>(nups)) {
    g_api->settop(L, base);
    g_hookTrampolineError = "unexpected trampoline proto layout";
    return nullptr;
  }
  g_api->pushvalue(L, -1);      // [cache, chunk, chunk]
  g_api->rawseti(L, -3, nups);  // cache[nups] = chunk
  g_api->settop(L, base);
  return child;
}

// Environment the trampoline closure sees: the dispatcher global plus an
// __index fallback to the closure's original environment, so global reads in
// the hooked function keep resolving the same way.
void pushHookEnvWrapper(State* L, void* closure) {
  const LuauVm::Layout& l = layout();
  g_api->createtable(L, 0, 1);
  g_api->pushcclosurek(L, u1HookDispatch, kHookDispatchKey, 0, u1ForwardCont);
  g_api->setfield(L, -2, kHookDispatchKey);
  void* env = readField<void*>(closure, l.closureEnv);
  if (env && g_api->setmetatable) {
    g_api->createtable(L, 0, 1);
    pushGcValue(L, env, kTypeTable);
    g_api->setfield(L, -2, "__index");
    g_api->setmetatable(L, -2);
  }
}



int u1HookFunction(State* L) {
  const LuauVm::Layout& l = layout();
  g_api->checktype(L, 1, kTypeFunction);
  g_api->checktype(L, 2, kTypeFunction);
  if (!g_hooksTable) return raise(L, "hookfunction: the hook registry is not initialized");
  void* closure = const_cast<void*>(g_api->topointer(L, 1));
  if (!closure) return raise(L, "hookfunction: invalid function");
  const bool isC = readField<uint8_t>(closure, l.closureIsC) != 0;
  void* originalEnv = readField<void*>(closure, l.closureEnv);
  auto existing = g_hooks.find(closure);
  if (existing != g_hooks.end()) {
    g_api->checkstack(L, 4);
    pushGcValue(L, g_hooksTable, kTypeTable);
    g_api->rawgeti(L, -1, existing->second.id);
    g_api->remove(L, -2);
    g_api->pushvalue(L, 2);
    g_api->rawseti(L, -2, 1);
    g_api->getfield(L, -1, "original");
    g_api->remove(L, -2);
    return 1;
  }
  g_api->checkstack(L, 24);
  // Original reference (built before the closure is mutated).
  if (isC) {
    void* fn = readField<void*>(closure, l.closureFunction);
    void* cont = readField<void*>(closure, l.closureContinuation);
    g_api->pushcclosurek(L, reinterpret_cast<LuauVm::CFunc>(fn), "hookoriginal", 0,
                         reinterpret_cast<LuauVm::Continuation>(cont));
  } else {
    g_api->pushvalue(L, 1);
    g_api->clonefunction(L, -1);
    restoreClonedEnv(L, closure);
    g_api->remove(L, -2);
  }
  // stack: [f, hook, originalRef]
  const uint8_t nupvalues = readField<uint8_t>(closure, l.closureNupvalues);
  void* trampolineProto = nullptr;
  if (!isC) {
    trampolineProto = hookTrampolineProto(L, nupvalues);
    if (!trampolineProto) {
      return raise(L, "hookfunction: could not build the hook trampoline (" + g_hookTrampolineError + ")");
    }
    if (g_api->setfenv) {
      const int wrapperIndex = g_api->gettop(L) + 1;
      pushHookEnvWrapper(L, closure);
      g_api->pushvalue(L, 1);             // f
      g_api->pushvalue(L, wrapperIndex);  // wrapper
      if (g_api->setfenv(L, -2) == 0) {
        return raise(L, "hookfunction: could not wrap the function environment");
      }
      g_api->remove(L, -1);  // drop f -> [f, hook, originalRef, wrapper]
    }
  }
  const int id = ++g_nextHookId;
  g_api->createtable(L, 0, 2);  // entry
  const int entryIndex = g_api->gettop(L);
  g_api->pushvalue(L, 2);
  g_api->rawseti(L, entryIndex, 1);
  g_api->pushvalue(L, 3);
  g_api->setfield(L, entryIndex, "original");
  pushGcValue(L, g_hooksTable, kTypeTable);
  g_api->pushvalue(L, entryIndex);
  g_api->rawseti(L, -2, id);
  g_api->remove(L, -1);
  HookRecord record;
  record.id = id;
  record.isC = isC ? 1 : 0;
  record.nupvalues = nupvalues;
  record.preload = readField<uint8_t>(closure, l.closurePreload);
  record.stacksize = readField<uint8_t>(closure, 3);
  record.env = originalEnv;
  record.proto = readField<void*>(closure, l.closureProto);
  std::memcpy(record.savedSlot0, static_cast<const char*>(closure) + l.closureUpvalues, 16);
  g_hooks[closure] = record;
  if (isC) {
    // A C closure is at least 0x30 bytes (sizeCclosure(0)), so patching the
    // continuation and function slots in place keeps its size, upvalues and
    // GC traversal identical.
    writeField<void*>(closure, l.closureContinuation, reinterpret_cast<void*>(u1ForwardCont));
    writeField<void*>(closure, l.closureFunction, reinterpret_cast<void*>(u1HookTrampoline));
  } else {
    // A Lua closure can be as small as 0x20 bytes (no upvalues), too small to
    // hold a C closure header, so swap its proto for the trampoline instead.
    writeField<void*>(closure, l.closureProto, trampolineProto);
    writeField<uint8_t>(closure, 3, readField<uint8_t>(trampolineProto, 4));
    if (g_api->barrier) g_api->barrier(L, closure, trampolineProto);
  }
  g_api->settop(L, 3);
  return 1;
}

int u1RestoreFunction(State* L) {
  const LuauVm::Layout& l = layout();
  g_api->checktype(L, 1, kTypeFunction);
  void* closure = const_cast<void*>(g_api->topointer(L, 1));
  auto it = closure ? g_hooks.find(closure) : g_hooks.end();
  if (it == g_hooks.end()) return raise(L, "restorefunction: function is not hooked");
  const HookRecord record = it->second;
  if (record.isC) {
    writeField<uint8_t>(closure, l.closureIsC, record.isC);
    writeField<uint8_t>(closure, l.closureNupvalues, record.nupvalues);
    writeField<uint8_t>(closure, l.closurePreload, record.preload);
    writeField<uint8_t>(closure, 3, record.stacksize);
    writeField<void*>(closure, l.closureEnv, record.env);
    writeField<void*>(closure, l.closureProto, record.proto);
    std::memcpy(static_cast<char*>(closure) + l.closureUpvalues, record.savedSlot0, 16);
  } else {
    writeField<void*>(closure, l.closureProto, record.proto);
    writeField<uint8_t>(closure, 3, record.stacksize);
    if (g_api->barrier) g_api->barrier(L, closure, record.proto);
    if (record.env && g_api->setfenv) {
      g_api->checkstack(L, 4);
      g_api->pushvalue(L, 1);
      pushGcValue(L, record.env, kTypeTable);
      g_api->setfenv(L, -2);
      g_api->remove(L, -1);
    }
  }
  if (g_hooksTable) {
    const int base = g_api->gettop(L);
    g_api->checkstack(L, 4);
    pushGcValue(L, g_hooksTable, kTypeTable);
    g_api->pushnil(L);
    g_api->rawseti(L, -2, record.id);
    g_api->settop(L, base);
  }
  g_hooks.erase(it);
  return 0;
}

int u1DirectMarker(State* L) {
  return raise(L, "hookmetamethod: internal direct-access marker invoked");
}

// old(self, ...) for a hooked metamethod: forwards to a C closure wrapping the
// original metamethod implementation (upvalue 1) with the same arguments.
int u1DirectOld(State* L) {
  const int nargs = g_api->gettop(L);
  g_api->pushvalue(L, kUpvalue1);
  g_api->insert(L, 1);
  return g_api->callyieldable(L, nargs, -1);
}

// Replaces base[0] with the hook TValue that is on top of the stack, shifting
// the nparams arguments one slot up: the hook is then called as
// hook(base[0], base[1], ..., base[nparams]).
void shiftInHookFromTop(State* L, const LuauVm::Layout& l, int nparams) {
  g_api->checkstack(L, 2);
  char* base = readField<char*>(L, l.stateBase);
  char* top = readField<char*>(L, l.stateTop);
  alignas(8) unsigned char hook[32] = {};
  std::memcpy(hook, top - l.tvalueSize, l.tvalueSize);
  for (int i = nparams - 1; i >= 0; --i) {
    std::memcpy(base + static_cast<uint64_t>(i + 1) * l.tvalueSize,
                base + static_cast<uint64_t>(i) * l.tvalueSize, l.tvalueSize);
  }
  std::memcpy(base, hook, l.tvalueSize);
}
void shiftInDirectHook(State* L, const LuauVm::Layout& l, int nparams) {
  g_api->checkstack(L, 2);
  g_api->pushvalue(L, kUpvalue1);
  shiftInHookFromTop(L, l, nparams);
}

// LOP_NAMECALLUDATA fast-path handler: the VM calls it with the stack set up
// like a C call frame (base[0] = self, base[1..] = arguments, L->namecall set)
// and expects the result count (or -1 when the hook yielded).
int u1NamecallTrampoline(State* L, void* udata, int atom, uint16_t* cachedslot, int utag) {
  (void)udata;
  (void)atom;
  (void)cachedslot;
  (void)utag;
  const LuauVm::Layout& l = layout();
  const int nparams = g_api->gettop(L);
  if (nparams < 1) return raise(L, "hookmetamethod: namecall without self");
  shiftInDirectHook(L, l, nparams);
  return g_api->callyieldable(L, nparams, -1);
}

// LOP_GETUDATAKS fast-path handler: base[0] = self, base[1] = key; the VM takes
// the value at L->top - 1 as the result.
void u1IndexTrampoline(State* L, void* udata, int atom, uint16_t* cachedslot, int utag) {
  (void)udata;
  (void)atom;
  (void)cachedslot;
  (void)utag;
  const LuauVm::Layout& l = layout();
  const int nparams = g_api->gettop(L);
  if (nparams < 2) return;
  shiftInDirectHook(L, l, nparams);
  g_api->call(L, nparams, 1);
}

// LOP_SETUDATAKS fast-path handler: base[0] = self, base[1] = key,
// base[2] = value.
void u1NewindexTrampoline(State* L, void* udata, int atom, uint16_t* cachedslot, int utag) {
  (void)udata;
  (void)atom;
  (void)cachedslot;
  (void)utag;
  const LuauVm::Layout& l = layout();
  const int nparams = g_api->gettop(L);
  if (nparams < 3) return;
  recordCallbackWrite(L);
  shiftInDirectHook(L, l, nparams);
  g_api->call(L, nparams, 0);
}

int u1HookMetamethod(State* L) {
  g_api->checkany(L, 1);
  size_t nameLength = 0;
  const char* name = g_api->checklstring(L, 2, &nameLength);
  g_api->checktype(L, 3, kTypeFunction);
  if (!g_api->getmetatable(L, 1)) return raise(L, "hookmetamethod: object has no metatable");
  const LuauVm::Layout& l = layout();
  g_api->checkstack(L, 12);
  // stack: [obj, name, hook, mt]
  int kind = -1;
  if (name && g_api->type(L, 1) == kTypeUserdata && g_api->touserdata && g_api->pushcclosurek &&
      g_api->callyieldable && g_api->call) {
    if (nameLength == 7 && std::memcmp(name, "__index", 7) == 0) {
      kind = 0;
    } else if (nameLength == 10 && std::memcmp(name, "__newindex", 10) == 0) {
      kind = 1;
    } else if (nameLength == 10 && std::memcmp(name, "__namecall", 10) == 0) {
      kind = 2;
    }
  }
  char* direct = nullptr;
  uint64_t directKey = 0;
  DirectHookRecord* record = nullptr;
  if (kind >= 0) {
    const char* payload = static_cast<const char*>(g_api->touserdata(L, 1));
    char* object = payload ? const_cast<char*>(payload) - l.gcHeaderSize : nullptr;
    void* g = readField<void*>(L, l.stateGlobal);
    if (object && g) {
      const uint8_t tag = readField<uint8_t>(object, l.gcObjectTag);
      const uint64_t fnOffset = kind == 0   ? l.udataDirectIndex
                                : kind == 1 ? l.udataDirectNewindex
                                            : l.udataDirectNamecall;
      const uint64_t tmOffset = kind == 0   ? l.udataDirectIndexTm
                                : kind == 1 ? l.udataDirectNewindexTm
                                            : l.udataDirectNamecallTm;
      char* entry = static_cast<char*>(g) + l.globalStateUdataDirect +
                    static_cast<uint64_t>(tag) * l.udataDirectStride;
      void* fn = readField<void*>(entry, fnOffset);
      if (fn) {
        directKey = static_cast<uint64_t>(tag) * 4 + static_cast<uint64_t>(kind);
        DirectHookRecord& candidate = g_directHooks[directKey];
        if (!candidate.originalFn) {
          candidate.originalFn = fn;
          void* origClosure = readField<void*>(entry + tmOffset, 0);
          if (origClosure && readField<uint8_t>(origClosure, l.closureIsC) != 0) {
            candidate.originalF = readField<void*>(origClosure, l.closureFunction);
          }
        }
        if (candidate.originalF) {
          direct = entry;
          record = &candidate;
        } else {
          g_directHooks.erase(directKey);
        }
      }
    }
  }
  // [obj, name, hook, mt] -> [obj, name, hook, mt, original]
  g_api->pushlstring(L, name, nameLength);
  g_api->rawget(L, -2);
  // mt[name] = hook; instance metatables are readonly, so toggle while writing.
  const bool readonly =
      g_api->getreadonly && g_api->setreadonly && g_api->getreadonly(L, 4) != 0;
  if (readonly) g_api->setreadonly(L, 4, 0);
  g_api->pushlstring(L, name, nameLength);
  g_api->pushvalue(L, 3);
  g_api->rawset(L, 4);
  if (readonly) g_api->setreadonly(L, 4, 1);
  if (direct && record) {
    const uint64_t fnOffset = kind == 0   ? l.udataDirectIndex
                              : kind == 1 ? l.udataDirectNewindex
                                          : l.udataDirectNamecall;
    const uint64_t tmOffset = kind == 0   ? l.udataDirectIndexTm
                              : kind == 1 ? l.udataDirectNewindexTm
                                          : l.udataDirectNamecallTm;
    // old = C closure with upvalue 1 = wrapper around the original implementation.
    g_api->pushcclosurek(L, reinterpret_cast<LuauVm::CFunc>(record->originalF),
                         "__unitedone_direct_original", 0, u1ForwardCont);
    g_api->pushcclosurek(L, u1DirectOld, "__unitedone_direct_old", 1, u1ForwardCont);
    g_api->replace(L, 5);  // [obj, name, hook, mt, old]
    // Marker closure (upvalue 1 = hook) becomes the cached metamethod TValue.
    // Only the namecall handler is yieldable (its VM opcode checks the return
    // value); __index/__newindex handlers cannot yield, so their marker keeps
    // a null continuation and a yield attempt raises instead of corrupting
    // the interpreter state.
    g_api->pushvalue(L, 3);
    g_api->pushcclosurek(L, u1DirectMarker, "__unitedone_direct_marker", 1,
                         kind == 2 ? u1ForwardCont : nullptr);
    char* top = readField<char*>(L, l.stateTop);
    record->markerClosure = readField<void*>(top - l.tvalueSize, 0);
    std::memcpy(direct + tmOffset, top - l.tvalueSize, l.tvalueSize);
    void* trampoline = kind == 2   ? reinterpret_cast<void*>(u1NamecallTrampoline)
                       : kind == 1 ? reinterpret_cast<void*>(u1NewindexTrampoline)
                                   : reinterpret_cast<void*>(u1IndexTrampoline);
    writeField<void*>(direct, fnOffset, trampoline);
    g_api->settop(L, 5);  // [obj, name, hook, mt, old]
  }
  g_api->remove(L, 4);  // [obj, name, hook, original/old]
  return 1;
}

int u1GetNamecallMethod(State* L) {
  const LuauVm::Layout& l = layout();
  void* namecall = readField<void*>(L, l.stateNamecall);
  if (!namecall) {
    g_api->pushnil(L);
    return 1;
  }
  const char* data = static_cast<const char*>(namecall) + l.tstringData;
  const uint32_t length = readField<uint32_t>(namecall, l.tstringLength);
  g_api->pushlstring(L, data, length);
  return 1;
}

int u1SetNamecallMethod(State* L) {
  const LuauVm::Layout& l = layout();
  const int t = g_api->type(L, 1);
  if (t == kTypeNil || t == kTypeNone) {
    writeField<void*>(L, l.stateNamecall, nullptr);
    return 0;
  }
  if (t != kTypeString) return raise(L, "setnamecallmethod: expected a string or nil");
  size_t length = 0;
  const char* text = g_api->tostring(L, 1, &length);
  g_api->pushlstring(L, text ? text : "", length);
  char* top = readField<char*>(L, l.stateTop);
  void* tstring = readField<void*>(top - l.tvalueSize, 0);
  g_api->settop(L, g_api->gettop(L) - 1);
  writeField<void*>(L, l.stateNamecall, tstring);
  return 0;
}

// -------------------------------------------------------- cache / clones --

int u1CacheIsCached(State* L) {
  const LuauVm::Layout& l = layout();
  bool cached = false;
  if (g_api->type(L, 1) == kTypeUserdata) {
    const char* payload = static_cast<const char*>(g_api->touserdata(L, 1));
    const char* object = payload ? payload - l.gcHeaderSize : nullptr;
    cached = object && readField<uint8_t>(object, l.gcObjectTag) == l.instanceUserdataTag &&
             g_uncachedUserdata.count(payload) == 0;
  }
  g_api->pushboolean(L, cached ? 1 : 0);
  return 1;
}

// Removes the instance userdata from Roblox's weak userdata cache (the table
// mapping lightuserdata instance pointers to their userdata wrapper) so the
// next property/child access creates a fresh wrapper.
bool removeFromInstanceCache(State* L, const void* payload) {
  const LuauVm::Layout& l = layout();
  State* main = static_cast<State*>(mainState());
  if (!main || !payload || !g_api->next || !g_api->rawset || !g_api->pushnil ||
      !g_api->pushvalue || !g_api->settop || !g_api->checkstack || !g_api->gettop) {
    return false;
  }
  if (readField<uint8_t>(main, 0) != 9) return false;
  std::vector<void*> tables;
  gc::forEachObject(l, main, [&](const char* object, uint8_t tt) {
    if (tt == 6) tables.push_back(const_cast<char*>(object));
  });
  bool removed = false;
  for (void* table : tables) {
    if (removed) break;
    g_api->checkstack(L, 8);
    const int base = g_api->gettop(L);
    pushGcValue(L, table, kTypeTable);
    const int tableIndex = base + 1;
    g_api->pushnil(L);
    while (g_api->next(L, tableIndex)) {
      bool match = false;
      if (g_api->type(L, -1) == kTypeUserdata) {
        match = g_api->touserdata(L, -1) == payload;
      }
      g_api->settop(L, -2);
      if (match) {
        g_api->pushvalue(L, -1);
        g_api->pushnil(L);
        g_api->rawset(L, tableIndex);
        g_api->settop(L, -2);
        removed = true;
        break;
      }
    }
    g_api->settop(L, base);
  }
  return removed;
}

int u1CacheInvalidate(State* L) {
  if (g_api->type(L, 1) == kTypeUserdata) {
    const void* payload = g_api->touserdata(L, 1);
    if (payload) {
      g_uncachedUserdata.insert(payload);
      removeFromInstanceCache(L, payload);
    }
  }
  return 0;
}

int u1CacheReplace(State* L) {
  const LuauVm::Layout& l = layout();
  if (g_api->type(L, 1) != kTypeUserdata || g_api->type(L, 2) != kTypeUserdata) {
    return raise(L, "cache.replace: expected two instances");
  }
  char* target = static_cast<char*>(g_api->touserdata(L, 1));
  const char* source = static_cast<const char*>(g_api->touserdata(L, 2));
  if (!target || !source) return raise(L, "cache.replace: invalid instance");
  std::memcpy(target, source, l.gcHeaderSize);
  g_uncachedUserdata.erase(target);
  return 0;
}

int u1CloneRef(State* L) {
  const LuauVm::Layout& l = layout();
  if (g_api->type(L, 1) != kTypeUserdata || !g_api->newuserdatatagged) {
    return raise(L, "cloneref: expected an instance");
  }
  char* payload = static_cast<char*>(g_api->touserdata(L, 1));
  if (!payload) return raise(L, "cloneref: expected an instance");
  char* object = payload - l.gcHeaderSize;
  if (readField<uint8_t>(object, l.gcObjectTag) != l.instanceUserdataTag) {
    return raise(L, "cloneref: expected an instance");
  }
  char* newPayload = static_cast<char*>(
      g_api->newuserdatatagged(L, l.gcHeaderSize, static_cast<int>(l.instanceUserdataTag)));
  if (!newPayload) return raise(L, "cloneref: could not allocate userdata");
  char* newObject = newPayload - l.gcHeaderSize;
  std::memcpy(newPayload, payload, l.gcHeaderSize);
  writeField<void*>(newObject, l.gcUserdataMetatable,
                    readField<void*>(object, l.gcUserdataMetatable));
  return 1;
}

int u1CompareInstances(State* L) {
  bool equal = false;
  if (g_api->type(L, 1) == kTypeUserdata && g_api->type(L, 2) == kTypeUserdata) {
    const char* first = static_cast<const char*>(g_api->touserdata(L, 1));
    const char* second = static_cast<const char*>(g_api->touserdata(L, 2));
    equal = first && second && readField<void*>(first, 0) == readField<void*>(second, 0);
  }
  g_api->pushboolean(L, equal ? 1 : 0);
  return 1;
}

// ------------------------------------------------------ platform tables ---

int u1GetHui(State* L) {
  const int base = g_api->gettop(L);
  g_api->checkstack(L, 8);
  g_api->getfield(L, kGlobalsIndex, "game");
  if (g_api->type(L, -1) != kTypeTable && g_api->type(L, -1) != kTypeUserdata) {
    g_api->settop(L, base);
    return raise(L, "gethui: game is not available");
  }
  g_api->getfield(L, -1, "GetService");
  if (g_api->type(L, -1) != kTypeFunction) {
    g_api->settop(L, base);
    return raise(L, "gethui: GetService is not available");
  }
  g_api->pushvalue(L, -2);  // game
  g_api->pushstring(L, "CoreGui");
  g_api->call(L, 2, 1);
  g_api->remove(L, -2);  // drop game
  return 1;
}

int u1ProtectGui(State* L) {
  g_api->checkany(L, 1);
  g_api->pushvalue(L, 1);
  return 1;
}

void pushHttpResponse(State* L, const HttpResponse& response) {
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
}

bool readHeaderTable(State* L, int index, HttpRequest& request) {
  if (g_api->type(L, index) != kTypeTable) return true;
  g_api->pushnil(L);
  while (g_api->next(L, index < 0 ? index - 1 : index)) {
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
  return true;
}

int httpCall(State* L, const char* method) {
  if (!g_env || !g_env->platform().httpRequest) {
    return raise(L, "http: HTTP is not available on this platform");
  }
  HttpRequest request;
  request.method = method;
  size_t urlLength = 0;
  const char* url = g_api->checklstring(L, 1, &urlLength);
  request.url.assign(url ? url : "", urlLength);
  if (std::strcmp(method, "POST") == 0) {
    if (g_api->type(L, 2) == kTypeString) {
      size_t bodyLength = 0;
      const char* body = g_api->tostring(L, 2, &bodyLength);
      request.body.assign(body ? body : "", bodyLength);
    }
    if (g_api->type(L, 3) == kTypeTable) readHeaderTable(L, 3, request);
  } else {
    if (g_api->type(L, 2) == kTypeTable) readHeaderTable(L, 2, request);
  }
  HttpResponse response;
  std::string error;
  if (!g_env->platform().httpRequest(request, response, error)) {
    return raise(L, "http: " + (error.empty() ? std::string("request failed") : error));
  }
  g_api->checkstack(L, 8);
  pushHttpResponse(L, response);
  return 1;
}

int u1HttpGet(State* L) { return httpCall(L, "GET"); }
int u1HttpPost(State* L) { return httpCall(L, "POST"); }

// ---------------------------------------------------------- crypto / lz4 --

std::optional<std::string> decodeMaybeBase64(std::string_view text) {
  if (auto decoded = crypto::base64Decode(text)) return decoded;
  return std::string(text);
}

int u1CryptBase64Encode(State* L) {
  size_t length = 0;
  const char* data = g_api->checklstring(L, 1, &length);
  const std::string encoded = crypto::base64Encode(std::string_view(data ? data : "", length));
  g_api->pushlstring(L, encoded.data(), encoded.size());
  return 1;
}

int u1CryptBase64Decode(State* L) {
  size_t length = 0;
  const char* data = g_api->checklstring(L, 1, &length);
  auto decoded = crypto::base64Decode(std::string_view(data ? data : "", length));
  if (!decoded) return raise(L, "crypt.base64decode: invalid base64 input");
  g_api->pushlstring(L, decoded->data(), decoded->size());
  return 1;
}

int u1CryptHash(State* L) {
  size_t dataLength = 0;
  const char* data = g_api->checklstring(L, 1, &dataLength);
  size_t algorithmLength = 0;
  const char* algorithm = g_api->optlstring(L, 2, "sha256", &algorithmLength);
  auto digest = crypto::hash(std::string_view(algorithm ? algorithm : "sha256", algorithmLength),
                             std::string_view(data ? data : "", dataLength));
  if (!digest) return raise(L, "crypt.hash: unsupported algorithm");
  g_api->pushlstring(L, digest->data(), digest->size());
  return 1;
}

int u1CryptGenerateKey(State* L) {
  const std::string key = crypto::base64Encode(crypto::randomBytes(32));
  g_api->pushlstring(L, key.data(), key.size());
  return 1;
}

int u1CryptGenerateBytes(State* L) {
  const int count = g_api->checkinteger(L, 1);
  if (count <= 0 || count > 1024 * 1024) {
    return raise(L, "crypt.generatebytes: size must be between 1 and 1048576");
  }
  const std::string bytes = crypto::base64Encode(crypto::randomBytes(static_cast<size_t>(count)));
  g_api->pushlstring(L, bytes.data(), bytes.size());
  return 1;
}

int u1CryptEncrypt(State* L) {
  size_t dataLength = 0, keyLength = 0, ivLength = 0, modeLength = 0;
  const char* data = g_api->checklstring(L, 1, &dataLength);
  const char* keyText = g_api->checklstring(L, 2, &keyLength);
  const char* ivText = g_api->optlstring(L, 3, "", &ivLength);
  const char* modeText = g_api->optlstring(L, 4, "CBC", &modeLength);
  const std::string key = *decodeMaybeBase64(std::string_view(keyText ? keyText : "", keyLength));
  std::string iv;
  if (ivLength > 0) iv = *decodeMaybeBase64(std::string_view(ivText, ivLength));
  std::string usedIv;
  auto encrypted = crypto::encrypt(std::string_view(data ? data : "", dataLength), key, iv,
                                   std::string_view(modeText ? modeText : "CBC", modeLength),
                                   &usedIv);
  if (!encrypted) return raise(L, "crypt.encrypt: encryption failed");
  g_api->pushlstring(L, encrypted->data(), encrypted->size());
  if (!usedIv.empty()) {
    const std::string encodedIv = crypto::base64Encode(usedIv);
    g_api->pushlstring(L, encodedIv.data(), encodedIv.size());
    return 2;
  }
  return 1;
}

int u1CryptDecrypt(State* L) {
  size_t dataLength = 0, keyLength = 0, ivLength = 0, modeLength = 0;
  const char* data = g_api->checklstring(L, 1, &dataLength);
  const char* keyText = g_api->checklstring(L, 2, &keyLength);
  const char* ivText = g_api->optlstring(L, 3, "", &ivLength);
  const char* modeText = g_api->optlstring(L, 4, "CBC", &modeLength);
  const std::string key = *decodeMaybeBase64(std::string_view(keyText ? keyText : "", keyLength));
  std::string iv;
  if (ivLength > 0) iv = *decodeMaybeBase64(std::string_view(ivText, ivLength));
  auto decrypted = crypto::decrypt(std::string_view(data ? data : "", dataLength), key, iv,
                                   std::string_view(modeText ? modeText : "CBC", modeLength));
  if (!decrypted) return raise(L, "crypt.decrypt: decryption failed");
  g_api->pushlstring(L, decrypted->data(), decrypted->size());
  return 1;
}

int u1Lz4Compress(State* L) {
  size_t length = 0;
  const char* data = g_api->checklstring(L, 1, &length);
  const std::string compressed = crypto::lz4Compress(std::string_view(data ? data : "", length));
  g_api->pushlstring(L, compressed.data(), compressed.size());
  return 1;
}

int u1Lz4Decompress(State* L) {
  size_t length = 0;
  const char* data = g_api->checklstring(L, 1, &length);
  const int size = g_api->checkinteger(L, 2);
  if (size < 0) return raise(L, "lz4decompress: size must not be negative");
  auto decompressed =
      crypto::lz4Decompress(std::string_view(data ? data : "", length), static_cast<size_t>(size));
  if (!decompressed) return raise(L, "lz4decompress: invalid LZ4 block");
  g_api->pushlstring(L, decompressed->data(), decompressed->size());
  return 1;
}

void registerFunctionTable(State* L, const char* tableName,
                           const std::vector<std::pair<const char*, LuauVm::CFunc>>& entries) {
  g_api->createtable(L, 0, static_cast<int>(entries.size()));
  for (const auto& entry : entries) {
    g_api->pushcclosurek(L, entry.second, entry.first, 0, nullptr);
    if (g_api->topointer && g_env) g_env->registerClosure(g_api->topointer(L, -1));
    g_api->setfield(L, -2, entry.first);
  }
  g_api->setfield(L, kGlobalsIndex, tableName);
}

// Registers a nested function table inside the table currently at the top of
// the stack, leaving the parent table in place.
void registerSubTable(State* L, const char* tableName,
                      const std::vector<std::pair<const char*, LuauVm::CFunc>>& entries) {
  g_api->createtable(L, 0, static_cast<int>(entries.size()));
  for (const auto& entry : entries) {
    g_api->pushcclosurek(L, entry.second, entry.first, 0, nullptr);
    if (g_api->topointer && g_env) g_env->registerClosure(g_api->topointer(L, -1));
    g_api->setfield(L, -2, entry.first);
  }
  g_api->setfield(L, -2, tableName);
}

// ---------------------------------------------------------------------------
// uo.*: UnitedOne's own API surface. Script-side helpers (time, bytes, JSON,
// protected closures) and process-level tools (raw memory access, instance
// tree serialization) that normally require server-side privileges.
// ---------------------------------------------------------------------------

#ifndef U1_BUILD_ID
#define U1_BUILD_ID "dev"
#endif

SelfProcess& uoProcess() {
  static SelfProcess process;
  return process;
}

bool uoNumber(State* L, int index, double* out) {
  if (!g_api->tonumberx) return false;
  int isNumber = 0;
  const double value = g_api->tonumberx(L, index, &isNumber);
  if (!isNumber) return false;
  *out = value;
  return true;
}

bool uoUnsigned(State* L, int index, uint64_t* out) {
  double value = 0.0;
  if (!uoNumber(L, index, &value) || !(value >= 0.0)) return false;
  *out = static_cast<uint64_t>(value);
  return true;
}

int uoInfo(State* L) {
  g_api->createtable(L, 0, 5);
  g_api->pushstring(L, "UnitedOne");
  g_api->setfield(L, -2, "name");
  g_api->pushstring(L, "1.0");
  g_api->setfield(L, -2, "version");
  g_api->pushstring(L, U1_BUILD_ID);
  g_api->setfield(L, -2, "build");
  const std::string platform(platformName(hostPlatform()));
  g_api->pushlstring(L, platform.data(), platform.size());
  g_api->setfield(L, -2, "platform");
  g_api->pushstring(L, "UnitedOne");
  g_api->setfield(L, -2, "executor");
  return 1;
}

// ---------------------------------------------------------------- uo.time --

int uoTimeNow(State* L) {
  const double seconds =
      std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
  g_api->pushnumber(L, seconds);
  return 1;
}

int uoTimeHighres(State* L) {
  static const auto origin = std::chrono::steady_clock::now();
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - origin).count();
  g_api->pushnumber(L, seconds);
  return 1;
}

int uoBench(State* L) {
  if (g_api->type(L, 1) != kTypeFunction) return raise(L, "uo.time.bench: expected a function");
  int iterations = 1000;
  double value = 0.0;
  if (uoNumber(L, 2, &value) && value >= 1.0) {
    iterations = static_cast<int>(std::min(value, 10000000.0));
  }
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < iterations; ++i) {
    g_api->pushvalue(L, 1);
    g_api->call(L, 0, 0);
  }
  const double elapsed =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  g_api->pushnumber(L, elapsed / static_cast<double>(iterations));
  return 1;
}

// --------------------------------------------------------------- uo.bytes --

int uoBytesHex(State* L) {
  size_t length = 0;
  const char* data = g_api->checklstring(L, 1, &length);
  static const char* digits = "0123456789abcdef";
  std::string out;
  out.reserve(length * 2);
  for (size_t i = 0; i < length; ++i) {
    const unsigned char byte = static_cast<unsigned char>(data ? data[i] : 0);
    out.push_back(digits[byte >> 4]);
    out.push_back(digits[byte & 0xF]);
  }
  g_api->pushlstring(L, out.data(), out.size());
  return 1;
}

int uoBytesUnhex(State* L) {
  size_t length = 0;
  const char* data = g_api->checklstring(L, 1, &length);
  if (length % 2 != 0) return raise(L, "uo.bytes.unhex: hex string must have an even length");
  const auto nibble = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  std::string out;
  out.reserve(length / 2);
  for (size_t i = 0; i < length; i += 2) {
    const int high = nibble(data[i]);
    const int low = nibble(data[i + 1]);
    if (high < 0 || low < 0) return raise(L, "uo.bytes.unhex: invalid hex digit");
    out.push_back(static_cast<char>((high << 4) | low));
  }
  g_api->pushlstring(L, out.data(), out.size());
  return 1;
}

// ---------------------------------------------------------------- uo.json --

constexpr int kUoJsonMaxDepth = 64;
constexpr size_t kUoJsonMaxNodes = 200000;

bool uoJsonFromLua(State* L, int index, Json* out, int depth, size_t* nodes) {
  if (depth > kUoJsonMaxDepth || *nodes > kUoJsonMaxNodes) return false;
  ++*nodes;
  if (index < 0) index = g_api->gettop(L) + index + 1;
  switch (g_api->type(L, index)) {
    case kTypeNil:
      *out = Json(nullptr);
      return true;
    case kTypeBoolean:
      *out = Json(g_api->toboolean(L, index) != 0);
      return true;
    case kTypeNumber: {
      double value = 0.0;
      if (!uoNumber(L, index, &value)) return false;
      if (std::isfinite(value) && value == std::floor(value) && std::fabs(value) < 9007199254740992.0) {
        *out = Json(static_cast<int64_t>(value));
      } else {
        *out = Json(value);
      }
      return true;
    }
    case kTypeString: {
      size_t length = 0;
      const char* text = g_api->tostring(L, index, &length);
      *out = Json(std::string(text ? text : "", length));
      return true;
    }
    case kTypeTable: {
      const int top = g_api->gettop(L);
      g_api->checkstack(L, 8);
      size_t count = 0;
      size_t maxIndex = 0;
      bool allStrings = true;
      bool allIntegers = true;
      g_api->pushnil(L);
      while (g_api->next(L, index)) {
        ++count;
        const int keyType = g_api->type(L, -2);
        if (keyType == kTypeString) {
          allIntegers = false;
        } else if (keyType == kTypeNumber) {
          allStrings = false;
          double key = 0.0;
          if (!uoNumber(L, -2, &key) || key < 1.0 || key != std::floor(key)) {
            allIntegers = false;
          } else if (static_cast<size_t>(key) > maxIndex) {
            maxIndex = static_cast<size_t>(key);
          }
        } else {
          allStrings = false;
          allIntegers = false;
        }
        g_api->settop(L, top + 1);
        if (count > kUoJsonMaxNodes) break;
      }
      g_api->settop(L, top);
      if (count == 0) {
        *out = Json::array();
        return true;
      }
      if (allStrings) {
        Json object = Json::object();
        g_api->pushnil(L);
        while (g_api->next(L, index)) {
          size_t keyLength = 0;
          const char* key = g_api->tostring(L, -2, &keyLength);
          Json value;
          const bool ok = uoJsonFromLua(L, -1, &value, depth + 1, nodes);
          g_api->settop(L, top + 1);
          if (!ok) {
            g_api->settop(L, top);
            return false;
          }
          object.set(std::string(key ? key : "", keyLength), std::move(value));
        }
        g_api->settop(L, top);
        *out = std::move(object);
        return true;
      }
      if (allIntegers && maxIndex == count) {
        Json array = Json::array();
        for (size_t i = 1; i <= count; ++i) {
          g_api->rawgeti(L, index, static_cast<int>(i));
          Json value;
          const bool ok = uoJsonFromLua(L, -1, &value, depth + 1, nodes);
          g_api->settop(L, top);
          if (!ok) return false;
          array.push(std::move(value));
        }
        *out = std::move(array);
        return true;
      }
      return false;
    }
    default:
      return false;
  }
}

int uoJsonEncode(State* L) {
  g_api->checkany(L, 1);
  Json value;
  size_t nodes = 0;
  if (!uoJsonFromLua(L, 1, &value, 0, &nodes)) {
    return raise(L, "uo.json.encode: value cannot be encoded (unsupported type or mixed table keys)");
  }
  const std::string text = value.dump(0);
  g_api->pushlstring(L, text.data(), text.size());
  return 1;
}

void uoPushJson(State* L, const Json& value, int depth) {
  if (depth > kUoJsonMaxDepth) {
    g_api->pushnil(L);
    return;
  }
  g_api->checkstack(L, 8);
  switch (value.type()) {
    case Json::Type::Null:
      g_api->pushnil(L);
      break;
    case Json::Type::Bool:
      g_api->pushboolean(L, value.asBool() ? 1 : 0);
      break;
    case Json::Type::Number:
      g_api->pushnumber(L, value.asDouble());
      break;
    case Json::Type::String: {
      const std::string& text = value.asString();
      g_api->pushlstring(L, text.data(), text.size());
      break;
    }
    case Json::Type::Array: {
      const Json::Array& items = value.items();
      g_api->createtable(L, static_cast<int>(items.size()), 0);
      int i = 1;
      for (const Json& item : items) {
        uoPushJson(L, item, depth + 1);
        g_api->rawseti(L, -2, i++);
      }
      break;
    }
    case Json::Type::Object: {
      const Json::Object& members = value.members();
      g_api->createtable(L, 0, static_cast<int>(members.size()));
      for (const auto& member : members) {
        g_api->pushlstring(L, member.first.data(), member.first.size());
        uoPushJson(L, member.second, depth + 1);
        g_api->rawset(L, -3);
      }
      break;
    }
  }
}

int uoJsonDecode(State* L) {
  size_t length = 0;
  const char* text = g_api->checklstring(L, 1, &length);
  auto parsed = Json::parse(std::string_view(text ? text : "", length));
  if (!parsed.ok()) {
    return raise(L, "uo.json.decode: " + parsed.error().message);
  }
  g_api->checkstack(L, 4);
  uoPushJson(L, parsed.value(), 0);
  return 1;
}

// ----------------------------------------------------------------- uo.mem --

constexpr size_t kUoMaxReadSize = 1 << 24;
constexpr size_t kUoMaxScanSize = 256 << 20;

int uoMemBase(State* L) {
  std::string name;
  if (g_api->type(L, 1) == kTypeString) {
    size_t length = 0;
    const char* text = g_api->tostring(L, 1, &length);
    name.assign(text ? text : "", length);
  }
  std::optional<ModuleInfo> module;
  if (!name.empty()) {
    module = findLoadedModule(name);
  } else {
    for (const char* candidate : {"Roblox", "libroblox.so", "RobloxPlayerBeta.exe", "RobloxPlayerBeta"}) {
      module = findLoadedModule(candidate);
      if (module) break;
    }
    if (!module) {
      for (const ModuleInfo& info : listLoadedModules()) {
        if (!module || info.base < module->base) module = info;
      }
    }
  }
  if (!module) {
    g_api->pushnil(L);
    return 1;
  }
  g_api->pushnumber(L, static_cast<double>(module->base));
  return 1;
}

int uoMemModules(State* L) {
  const std::vector<ModuleInfo> modules = listLoadedModules();
  g_api->checkstack(L, 8);
  g_api->createtable(L, static_cast<int>(modules.size()), 0);
  int i = 1;
  for (const ModuleInfo& info : modules) {
    g_api->createtable(L, 0, 3);
    g_api->pushlstring(L, info.name.data(), info.name.size());
    g_api->setfield(L, -2, "name");
    g_api->pushnumber(L, static_cast<double>(info.base));
    g_api->setfield(L, -2, "base");
    g_api->pushnumber(L, static_cast<double>(info.size));
    g_api->setfield(L, -2, "size");
    g_api->rawseti(L, -2, i++);
  }
  return 1;
}

int uoMemRead(State* L) {
  uint64_t address = 0;
  if (!uoUnsigned(L, 1, &address) || address == 0) return raise(L, "uo.mem.read: expected an address");
  double size = 0.0;
  if (!uoNumber(L, 2, &size) || size < 1.0) return raise(L, "uo.mem.read: expected a positive size");
  if (size > static_cast<double>(kUoMaxReadSize)) return raise(L, "uo.mem.read: size is too large");
  std::string buffer(static_cast<size_t>(size), '\0');
  if (!uoProcess().readMemory(static_cast<uintptr_t>(address), buffer.data(), buffer.size())) {
    g_api->pushnil(L);
    return 1;
  }
  g_api->pushlstring(L, buffer.data(), buffer.size());
  return 1;
}

int uoMemWrite(State* L) {
  uint64_t address = 0;
  if (!uoUnsigned(L, 1, &address) || address == 0) return raise(L, "uo.mem.write: expected an address");
  size_t length = 0;
  const char* data = g_api->checklstring(L, 2, &length);
  if (length == 0) return raise(L, "uo.mem.write: expected data");
  if (length > kUoMaxReadSize) return raise(L, "uo.mem.write: data is too large");
  const bool ok =
      uoProcess().writeMemory(static_cast<uintptr_t>(address), data ? data : "", length);
  g_api->pushboolean(L, ok ? 1 : 0);
  return 1;
}

int uoMemReadNumber(State* L, size_t width, bool floating) {
  uint64_t address = 0;
  if (!uoUnsigned(L, 1, &address) || address == 0) return raise(L, "uo.mem.read: expected an address");
  unsigned char bytes[8] = {};
  if (!uoProcess().readMemory(static_cast<uintptr_t>(address), bytes, width)) {
    g_api->pushnil(L);
    return 1;
  }
  if (floating) {
    if (width == 4) {
      float value = 0.0f;
      std::memcpy(&value, bytes, sizeof(value));
      g_api->pushnumber(L, static_cast<double>(value));
    } else {
      double value = 0.0;
      std::memcpy(&value, bytes, sizeof(value));
      g_api->pushnumber(L, value);
    }
    return 1;
  }
  uint64_t value = 0;
  for (size_t i = 0; i < width; ++i) value |= static_cast<uint64_t>(bytes[i]) << (i * 8);
  g_api->pushnumber(L, static_cast<double>(value));
  return 1;
}

int uoMemWriteNumber(State* L, size_t width, bool floating) {
  uint64_t address = 0;
  if (!uoUnsigned(L, 1, &address) || address == 0) return raise(L, "uo.mem.write: expected an address");
  double number = 0.0;
  if (!uoNumber(L, 2, &number)) return raise(L, "uo.mem.write: expected a number");
  unsigned char bytes[8] = {};
  if (floating) {
    if (width == 4) {
      const float value = static_cast<float>(number);
      std::memcpy(bytes, &value, sizeof(value));
    } else {
      std::memcpy(bytes, &number, sizeof(number));
    }
  } else {
    const uint64_t value = static_cast<uint64_t>(number);
    for (size_t i = 0; i < width; ++i) bytes[i] = static_cast<unsigned char>((value >> (i * 8)) & 0xFF);
  }
  const bool ok = uoProcess().writeMemory(static_cast<uintptr_t>(address), bytes, width);
  g_api->pushboolean(L, ok ? 1 : 0);
  return 1;
}

int uoMemReadU8(State* L) { return uoMemReadNumber(L, 1, false); }
int uoMemReadU16(State* L) { return uoMemReadNumber(L, 2, false); }
int uoMemReadU32(State* L) { return uoMemReadNumber(L, 4, false); }
int uoMemReadU64(State* L) { return uoMemReadNumber(L, 8, false); }
int uoMemReadF32(State* L) { return uoMemReadNumber(L, 4, true); }
int uoMemReadF64(State* L) { return uoMemReadNumber(L, 8, true); }
int uoMemWriteU8(State* L) { return uoMemWriteNumber(L, 1, false); }
int uoMemWriteU16(State* L) { return uoMemWriteNumber(L, 2, false); }
int uoMemWriteU32(State* L) { return uoMemWriteNumber(L, 4, false); }
int uoMemWriteU64(State* L) { return uoMemWriteNumber(L, 8, false); }
int uoMemWriteF32(State* L) { return uoMemWriteNumber(L, 4, true); }
int uoMemWriteF64(State* L) { return uoMemWriteNumber(L, 8, true); }

int uoMemReadString(State* L) {
  uint64_t address = 0;
  if (!uoUnsigned(L, 1, &address) || address == 0) {
    return raise(L, "uo.mem.readstring: expected an address");
  }
  size_t limit = 256;
  double value = 0.0;
  if (uoNumber(L, 2, &value) && value >= 1.0) limit = static_cast<size_t>(std::min(value, 4096.0));
  std::string out;
  char buffer[64];
  uint64_t cursor = address;
  while (out.size() < limit) {
    const size_t chunk = std::min(sizeof(buffer), limit - out.size());
    if (!uoProcess().readMemory(static_cast<uintptr_t>(cursor), buffer, chunk)) break;
    bool done = false;
    for (size_t i = 0; i < chunk; ++i) {
      if (buffer[i] == '\0') {
        done = true;
        break;
      }
      out.push_back(buffer[i]);
    }
    if (done) break;
    cursor += chunk;
  }
  g_api->pushlstring(L, out.data(), out.size());
  return 1;
}

int uoMemFind(State* L) {
  uint64_t start = 0;
  if (!uoUnsigned(L, 1, &start) || start == 0) return raise(L, "uo.mem.find: expected a start address");
  uint64_t size = 0;
  if (!uoUnsigned(L, 2, &size) || size == 0) return raise(L, "uo.mem.find: expected a size");
  if (size > kUoMaxScanSize) return raise(L, "uo.mem.find: size is too large");
  size_t patternLength = 0;
  const char* pattern = g_api->checklstring(L, 3, &patternLength);
  if (!pattern || patternLength == 0) return raise(L, "uo.mem.find: expected a pattern");
  std::string mask(patternLength, static_cast<char>(0xFF));
  if (g_api->type(L, 4) == kTypeString) {
    size_t maskLength = 0;
    const char* maskText = g_api->tostring(L, 4, &maskLength);
    mask.assign(maskText ? maskText : "", maskLength);
    if (mask.size() < patternLength) mask.resize(patternLength, static_cast<char>(0xFF));
  }
  const size_t chunkSize = 1 << 16;
  std::string buffer(chunkSize, '\0');
  uint64_t offset = 0;
  while (offset < size) {
    const size_t want = static_cast<size_t>(std::min<uint64_t>(chunkSize, size - offset));
    if (!uoProcess().readMemory(static_cast<uintptr_t>(start + offset), buffer.data(), want)) {
      offset += want;
      continue;
    }
    for (size_t i = 0; i + patternLength <= want; ++i) {
      if ((buffer[i] & mask[0]) != (pattern[0] & mask[0])) continue;
      bool match = true;
      for (size_t j = 1; j < patternLength; ++j) {
        if ((buffer[i + j] & mask[j]) != (pattern[j] & mask[j])) {
          match = false;
          break;
        }
      }
      if (match) {
        g_api->pushnumber(L, static_cast<double>(start + offset + i));
        return 1;
      }
    }
    offset += want;
  }
  g_api->pushnil(L);
  return 1;
}

// ------------------------------------------------------------------ uo.fn --

std::unordered_set<void*>& uoProtectedClosures() {
  static std::unordered_set<void*> closures;
  return closures;
}

int uoProtectedCounter() {
  static int counter = 0;
  return ++counter;
}

int uoFnProtect(State* L) {
  if (g_api->type(L, 1) != kTypeFunction) return raise(L, "uo.fn.protect: expected a function");
  const void* source = g_api->topointer ? g_api->topointer(L, 1) : nullptr;
  if (g_api->tocfunction(L, 1) == nullptr) {
    g_api->clonefunction(L, 1);
    if (source) restoreClonedEnv(L, const_cast<void*>(source));
  } else {
    g_api->pushvalue(L, 1);
    g_api->pushcclosurek(L, u1ForwardThunk, "uo.fn.protect", 1, u1ForwardCont);
  }
  const int cloneIndex = g_api->gettop(L);
  void* clone = g_api->topointer ? const_cast<void*>(g_api->topointer(L, -1)) : nullptr;
  if (clone) {
    uoProtectedClosures().insert(clone);
    if (g_env) g_env->registerClosure(clone);
    g_api->checkstack(L, 8);
    g_api->getfield(L, kGlobalsIndex, kGenvKey);
    if (g_api->type(L, -1) == kTypeTable) {
      g_api->getfield(L, -1, "__unitedone_protected");
      if (g_api->type(L, -1) != kTypeTable) {
        g_api->settop(L, cloneIndex + 1);
        g_api->createtable(L, 0, 0);
        g_api->pushvalue(L, -1);
        g_api->setfield(L, cloneIndex + 1, "__unitedone_protected");
      }
      g_api->pushvalue(L, cloneIndex);
      g_api->rawseti(L, -2, uoProtectedCounter());
    }
  }
  g_api->settop(L, cloneIndex);
  return 1;
}

int uoFnIsProtected(State* L) {
  if (g_api->type(L, 1) != kTypeFunction) return raise(L, "uo.fn.isprotected: expected a function");
  const void* pointer = g_api->topointer ? g_api->topointer(L, 1) : nullptr;
  const bool protectedClosure =
      pointer && uoProtectedClosures().count(const_cast<void*>(pointer)) != 0;
  g_api->pushboolean(L, protectedClosure ? 1 : 0);
  return 1;
}

// ------------------------------------------------------------ uo.instance --

// Calls the engine's instance __index closure to read `property` and leaves
// the result on top of the stack. Returns false when instance access is
// unavailable.
bool uoInstanceProperty(State* L, int instanceIndex, const char* property) {
  if (!g_instanceIndexOriginalValid) return false;
  g_api->checkstack(L, 6);
  pushRawTValue(L, g_instanceIndexOriginalTv);
  g_api->pushvalue(L, instanceIndex);
  g_api->pushstring(L, property);
  g_api->call(L, 2, 1);
  return true;
}

// Calls a method on an instance through the engine's __index closure. Extra
// arguments are copied from the positive stack slots [extraArgStart, ...).
bool uoInstanceMethod(State* L, int instanceIndex, const char* method, int extraArgs,
                      int extraArgStart, int results) {
  if (!g_instanceIndexOriginalValid) return false;
  const int top = g_api->gettop(L);
  g_api->checkstack(L, 10 + extraArgs);
  pushRawTValue(L, g_instanceIndexOriginalTv);
  g_api->pushvalue(L, instanceIndex);
  g_api->pushstring(L, method);
  g_api->call(L, 2, 1);
  if (g_api->type(L, -1) != kTypeFunction) {
    g_api->settop(L, top);
    return false;
  }
  g_api->pushvalue(L, instanceIndex);
  for (int i = 0; i < extraArgs; ++i) g_api->pushvalue(L, extraArgStart + i);
  g_api->call(L, 1 + extraArgs, results);
  return g_api->gettop(L) == top + results;
}

bool uoReadStringProperty(State* L, int instanceIndex, const char* property, std::string* out) {
  if (!uoInstanceProperty(L, instanceIndex, property)) return false;
  size_t length = 0;
  const char* text = g_api->type(L, -1) == kTypeString ? g_api->tostring(L, -1, &length) : nullptr;
  out->assign(text ? text : "", length);
  return true;
}

int uoInstanceName(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "uo.instance.name: expected an Instance");
  if (!uoInstanceProperty(L, 1, "Name")) return raise(L, "uo.instance.name: instance access is unavailable");
  return 1;
}

int uoInstanceClass(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "uo.instance.class: expected an Instance");
  if (!uoInstanceProperty(L, 1, "ClassName")) {
    return raise(L, "uo.instance.class: instance access is unavailable");
  }
  return 1;
}

int uoInstanceParent(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "uo.instance.parent: expected an Instance");
  if (!uoInstanceProperty(L, 1, "Parent")) {
    return raise(L, "uo.instance.parent: instance access is unavailable");
  }
  return 1;
}

int uoInstanceGet(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "uo.instance.get: expected an Instance");
  size_t length = 0;
  const char* property = g_api->checklstring(L, 2, &length);
  const std::string name(property ? property : "", length);
  if (name.find('\0') != std::string::npos) return raise(L, "uo.instance.get: invalid property name");
  if (!uoInstanceProperty(L, 1, name.c_str())) {
    return raise(L, "uo.instance.get: instance access is unavailable");
  }
  return 1;
}

int uoInstancePath(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "uo.instance.path: expected an Instance");
  if (!g_instanceIndexOriginalValid) return raise(L, "uo.instance.path: instance access is unavailable");
  const int base = g_api->gettop(L);
  g_api->checkstack(L, 16);
  std::vector<std::string> parts;
  g_api->pushvalue(L, 1);
  const int currentIndex = base + 1;
  bool isGame = false;
  for (int depth = 0; depth < 256; ++depth) {
    std::string name;
    if (!uoReadStringProperty(L, currentIndex, "Name", &name)) break;
    g_api->settop(L, currentIndex + 1);
    if (!uoInstanceProperty(L, currentIndex, "Parent")) break;
    if (g_api->type(L, -1) != kTypeUserdata) {
      g_api->settop(L, currentIndex + 1);
      const void* pointer = instancePointerArg(L, currentIndex);
      if (g_gameInstanceObject && pointer == g_gameInstanceObject) isGame = true;
      break;
    }
    parts.push_back(name);
    g_api->replace(L, currentIndex);
  }
  g_api->settop(L, base);
  std::string path = isGame ? "game" : "";
  for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
    if (!path.empty()) path.push_back('.');
    path += *it;
  }
  g_api->pushlstring(L, path.data(), path.size());
  return 1;
}

int uoInstanceChildren(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "uo.instance.children: expected an Instance");
  if (!uoInstanceMethod(L, 1, "GetChildren", 0, 0, 1)) {
    return raise(L, "uo.instance.children: instance access is unavailable");
  }
  return 1;
}

int uoInstanceDescendants(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) {
    return raise(L, "uo.instance.descendants: expected an Instance");
  }
  if (!uoInstanceMethod(L, 1, "GetDescendants", 0, 0, 1)) {
    return raise(L, "uo.instance.descendants: instance access is unavailable");
  }
  return 1;
}

int uoInstanceFind(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) return raise(L, "uo.instance.find: expected an Instance");
  if (g_api->type(L, 2) != kTypeString) return raise(L, "uo.instance.find: expected a child name");
  if (!uoInstanceMethod(L, 1, "FindFirstChild", 1, 2, 1)) {
    return raise(L, "uo.instance.find: instance access is unavailable");
  }
  return 1;
}

void uoSerializeInstance(State* L, int instanceIndex, int depth, int* nodes) {
  g_api->checkstack(L, 16);
  g_api->createtable(L, 0, 3);
  const int tableIndex = g_api->gettop(L);
  std::string text;
  if (uoReadStringProperty(L, instanceIndex, "Name", &text)) {
    g_api->settop(L, tableIndex);
    g_api->pushlstring(L, text.data(), text.size());
    g_api->setfield(L, tableIndex, "Name");
  }
  if (uoReadStringProperty(L, instanceIndex, "ClassName", &text)) {
    g_api->settop(L, tableIndex);
    g_api->pushlstring(L, text.data(), text.size());
    g_api->setfield(L, tableIndex, "ClassName");
  }
  g_api->settop(L, tableIndex);
  if (depth <= 0 || *nodes >= 5000) return;
  if (!uoInstanceMethod(L, instanceIndex, "GetChildren", 0, 0, 1)) return;
  const int childrenIndex = g_api->gettop(L);
  if (g_api->type(L, childrenIndex) != kTypeTable) {
    g_api->settop(L, tableIndex);
    return;
  }
  g_api->createtable(L, 0, 0);
  const int listIndex = g_api->gettop(L);
  for (int i = 1; i <= 2000 && *nodes < 5000; ++i) {
    g_api->rawgeti(L, childrenIndex, i);
    if (g_api->type(L, -1) != kTypeUserdata) break;
    const int childIndex = g_api->gettop(L);
    ++*nodes;
    uoSerializeInstance(L, childIndex, depth - 1, nodes);
    g_api->rawseti(L, listIndex, i);
    g_api->settop(L, childIndex);
  }
  g_api->settop(L, listIndex);
  g_api->setfield(L, tableIndex, "Children");
  g_api->settop(L, tableIndex);
}

int uoInstanceSerialize(State* L) {
  if (g_api->type(L, 1) != kTypeUserdata) {
    return raise(L, "uo.instance.serialize: expected an Instance");
  }
  if (!g_instanceIndexOriginalValid) {
    return raise(L, "uo.instance.serialize: instance access is unavailable");
  }
  int depth = 1;
  double value = 0.0;
  if (uoNumber(L, 2, &value)) depth = static_cast<int>(std::min(std::max(value, 0.0), 8.0));
  int nodes = 0;
  uoSerializeInstance(L, 1, depth, &nodes);
  return 1;
}

void registerUoTable(State* L) {
  if (!g_api->createtable || !g_api->setfield || !g_api->pushcclosurek || !g_api->pushstring ||
      !g_api->pushlstring || !g_api->pushvalue) {
    return;
  }
  g_api->createtable(L, 0, 8);
  g_api->pushstring(L, "UnitedOne");
  g_api->setfield(L, -2, "name");
  g_api->pushstring(L, "1.0");
  g_api->setfield(L, -2, "version");
  g_api->pushstring(L, U1_BUILD_ID);
  g_api->setfield(L, -2, "build");
  const std::string platform(platformName(hostPlatform()));
  g_api->pushlstring(L, platform.data(), platform.size());
  g_api->setfield(L, -2, "platform");
  g_api->pushcclosurek(L, uoInfo, "info", 0, nullptr);
  if (g_api->topointer && g_env) g_env->registerClosure(g_api->topointer(L, -1));
  g_api->setfield(L, -2, "info");
  registerSubTable(L, "time",
                   {{"now", uoTimeNow}, {"highres", uoTimeHighres}, {"bench", uoBench}});
  registerSubTable(L, "bytes", {{"hex", uoBytesHex}, {"unhex", uoBytesUnhex}});
  registerSubTable(L, "json", {{"encode", uoJsonEncode}, {"decode", uoJsonDecode}});
  registerSubTable(L, "mem",
                   {{"base", uoMemBase},
                    {"modules", uoMemModules},
                    {"read", uoMemRead},
                    {"write", uoMemWrite},
                    {"readstring", uoMemReadString},
                    {"find", uoMemFind},
                    {"readu8", uoMemReadU8},
                    {"readu16", uoMemReadU16},
                    {"readu32", uoMemReadU32},
                    {"readu64", uoMemReadU64},
                    {"readf32", uoMemReadF32},
                    {"readf64", uoMemReadF64},
                    {"writeu8", uoMemWriteU8},
                    {"writeu16", uoMemWriteU16},
                    {"writeu32", uoMemWriteU32},
                    {"writeu64", uoMemWriteU64},
                    {"writef32", uoMemWriteF32},
                    {"writef64", uoMemWriteF64}});
  registerSubTable(L, "fn", {{"protect", uoFnProtect}, {"isprotected", uoFnIsProtected}, {"bench", uoBench}});
  registerSubTable(L, "instance",
                   {{"name", uoInstanceName},
                    {"class", uoInstanceClass},
                    {"parent", uoInstanceParent},
                    {"get", uoInstanceGet},
                    {"path", uoInstancePath},
                    {"children", uoInstanceChildren},
                    {"descendants", uoInstanceDescendants},
                    {"find", uoInstanceFind},
                    {"serialize", uoInstanceSerialize}});
  g_api->setfield(L, kGlobalsIndex, "uo");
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

bool hasGcApi(const LuauVm::Api& api) {
  return api.type && api.checktype && api.checkany && api.checkinteger && api.pushinteger &&
         api.pushboolean && api.pushnil && api.pushlstring && api.pushstring && api.pushvalue &&
         api.tostring && api.touserdata && api.topointer && api.createtable && api.rawget &&
         api.rawset && api.rawgeti && api.rawseti && api.getfield && api.setfield &&
         api.getmetatable && api.clonefunction && api.newuserdatatagged && api.call && api.insert &&
         api.remove && api.settop && api.gettop && api.checkstack && api.error && api.callyieldable &&
         api.tothread && api.pushcclosurek && api.optlstring && api.rawseti;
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
  if (hasProtoApi(api)) {
    api.pushcclosurek(L, u1DebugGetInfo, "getinfo", 0, nullptr);
    if (api.topointer && g_env) g_env->registerClosure(api.topointer(L, -1));
    api.setfield(L, -2, "getinfo");
  } else {
    api.getfield(L, -2, "info");    // [env, real, wrapped, info?]
    if (api.type(L, -1) == kTypeFunction) {
      api.setfield(L, -2, "getinfo");
    } else {
      api.remove(L, -1);
    }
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
  // Mirror the extra debug helpers onto the engine's debug table so
  // getfenv(0).debug.* finds them (the UNC suite walks getfenv(0)).
  const char* debugCopyNames[] = {"getinfo",     "getupvalue",  "setupvalue",
                                  "getupvalues", "getconstants", "getconstant",
                                  "setconstant", "getprotos",   "getproto",
                                  "getstack",    "setstack"};
  for (const char* name : debugCopyNames) {
    api.getfield(L, -1, name);  // [env, real, wrapped, helper?]
    if (api.type(L, -1) == kTypeFunction) {
      // Roblox's debug table is readonly: writing to it without lifting the
      // flag raises a Lua error that longjmps out of the postresume hook.
      const bool readonly = api.getreadonly && api.getreadonly(L, -3) != 0;
      if (readonly && api.setreadonly) api.setreadonly(L, -3, 0);
      api.setfield(L, -3, name);  // real[name] = helper; pops the helper
      if (readonly && api.setreadonly) api.setreadonly(L, -2, 1);  // real is -2 now
    } else {
      api.remove(L, -1);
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
  api.setfield(L, -2, "_G");                 // [env]
  api.pushvalue(L, -1);                      // [env, env]
  api.setfield(L, kGlobalsIndex, kGenvKey);  // [env]
  api.settop(L, top);
  *ready = true;
}

}  // namespace

// Delivers queued platform events (WebSocket OnMessage/OnClose) into the Lua
// state on the VM thread. Runs with error protection so a failing callback
// never unwinds through the engine.
void LuauEnvironment::pumpEvents(void* thread) {
  if (!g_api || !thread || !platform_.webSocketPoll) return;
  State* L = static_cast<State*>(thread);
  if (!g_api->type || !g_api->gettop || !g_api->settop || !g_api->checkstack) return;
  int id = 0;
  int kind = 0;
  std::string payload;
  int budget = 64;
  while (budget-- > 0 && platform_.webSocketPoll(id, kind, payload)) {
    const int top = g_api->gettop(L);
    g_api->checkstack(L, 8);
    pushEnvTable(L, kWebSocketsKey);
    if (g_api->type(L, -1) != kTypeTable) {
      g_api->settop(L, top);
      continue;
    }
    g_api->pushnumber(L, static_cast<double>(id));
    g_api->rawget(L, -2);
    if (g_api->type(L, -1) != kTypeTable) {
      g_api->settop(L, top);
      continue;
    }
    g_api->getfield(L, -1, kind == 0 ? "OnMessage" : "OnClose");
    if (g_api->type(L, -1) == kTypeFunction) {
      if (kind == 0) {
        g_api->pushlstring(L, payload.data(), payload.size());
        protectedCall(L, 1, 0);
      } else {
        protectedCall(L, 0, 0);
      }
    }
    g_api->settop(L, top);
  }
}

LuauEnvironment::LuauEnvironment(LuauVm::Api api) : api_(api) {}

LuauEnvironment::~LuauEnvironment() {
  if (g_env == this) g_env = nullptr;
  if (g_api == &api_) g_api = nullptr;
}

void LuauEnvironment::registerClosure(const void* closure) {
  if (!closure) return;
  executorClosures_[closure] = closureIdentity(closure, layout_);
}

bool LuauEnvironment::isExecutorClosure(const void* closure) const {
  if (!closure) return false;
  auto it = executorClosures_.find(closure);
  if (it != executorClosures_.end() && it->second == closureIdentity(closure, layout_)) {
    return true;
  }
  if (readField<uint8_t>(closure, layout_.closureIsC) == 0) {
    const void* proto = readField<const void*>(closure, layout_.closureProto);
    if (proto && executorProtos_.count(proto) != 0) return true;
  }
  return false;
}

void registerDrawingTable(State* L) {
  g_api->createtable(L, 0, 2);
  g_api->pushcclosurek(L, u1DrawingNew, "new", 0, nullptr);
  if (g_api->topointer && g_env) g_env->registerClosure(g_api->topointer(L, -1));
  g_api->setfield(L, -2, "new");
  g_api->createtable(L, 0, 4);
  g_api->pushnumber(L, 0);
  g_api->setfield(L, -2, "UI");
  g_api->pushnumber(L, 1);
  g_api->setfield(L, -2, "System");
  g_api->pushnumber(L, 2);
  g_api->setfield(L, -2, "Plex");
  g_api->pushnumber(L, 3);
  g_api->setfield(L, -2, "Monospace");
  g_api->setfield(L, -2, "Fonts");
  g_api->setfield(L, kGlobalsIndex, "Drawing");
}

void registerWebSocketTable(State* L) {
  g_api->createtable(L, 0, 1);
  g_api->pushcclosurek(L, u1WebSocketConnect, "connect", 0, nullptr);
  if (g_api->topointer && g_env) g_env->registerClosure(g_api->topointer(L, -1));
  g_api->setfield(L, -2, "connect");
  g_api->setfield(L, kGlobalsIndex, "WebSocket");
}

const char* const* LuauEnvironment::globalNames() {
  static const char* names[] = {
      "unitedone_version", "unitedone_echo",   "unitedone_add",   "unitedone_enabled",
      "unitedone_typeof",  "getgenv",           "getrenv",         "loadstring",
      "checkcaller",       "__unitedone_runner_begin", "__unitedone_runner_end",
      "iscclosure",        "islclosure",        "isexecutorclosure",
      "checkclosure",      "isourclosure",      "getrawmetatable",   "setrawmetatable",   "isreadonly",      "setreadonly",
      "makewriteable",     "readfile",          "writefile",       "appendfile",
      "listfiles",         "isfile",            "isfolder",        "delfile",
      "delfolder",         "makefolder",        "loadfile",        "dofile",
      "newcclosure",       "clonefunction",     "setclipboard",    "getclipboard",
      "toclipboard",       "setrbxclipboard",   "isrbxactive",     "isgameactive",
      "identifyexecutor",
      "getexecutorname",   "getupvalue",        "setupvalue",      "getupvalues",
      "request",           "http_request",      "getthreadidentity", "getidentity",
      "getthreadcontext",  "get_thread_identity", "setthreadidentity", "setidentity",
      "setthreadcontext",  "set_thread_identity", "getgc",           "getgco",
      "getinstances",      "getnilinstances",    "getscripts",      "getloadedmodules",
      "getrunningscripts", "getsenv",            "getscriptclosure", "getscriptfunction",
      "getcallingscript",  "getreg",             "isscriptable",    "setscriptable",
      "gethiddenproperty", "sethiddenproperty",  "getcallbackvalue", "getconnections",   "firesignal",      "fireclickdetector", "fireproximityprompt", "queue_on_teleport", "queueonteleport", "hookfunction",    "replaceclosure",
      "restorefunction",   "hookmetamethod",     "getnamecallmethod", "setnamecallmethod",
      "cloneref",          "compareinstances",   "cache",           "http",
      "crypt",             "base64",             "base64_encode",   "base64_decode",
      "lz4compress",       "lz4decompress",      "gethui",          "protectgui",
      "Drawing",           "isrenderobj",        "getrenderproperty", "setrenderproperty",
      "cleardrawcache",    "WebSocket",          "uo",              "getfflag",          "setfflag",           "setfpscap",       "rconsoleprint",
      "rconsoleinfo",      "rconsolewarn",       "rconsoleerr",     "rconsoleclear",
      "rconsolename",      "rconsoleinput",      "consoleclear",    "messagebox",
      "rconsolecreate",    "consolecreate",      "rconsoledestroy", "consoledestroy",
      "rconsolesettitle",  "consolesettitle",    "consoleinput",    "consoleprint",
      "getscripthash",     "getcustomasset",     "getscriptbytecode", "dumpstring",
      nullptr,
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
  registerGlobal(L, u1RunnerBegin, "__unitedone_runner_begin");
  registerGlobal(L, u1RunnerEnd, "__unitedone_runner_end");
  if (hasClosureApi(api_)) {
    registerGlobal(L, u1IsCClosure, "iscclosure");
    registerGlobal(L, u1IsLClosure, "islclosure");
  }
  if (hasExecutorClosureApi(api_)) {
    registerGlobal(L, u1IsExecutorClosure, "isexecutorclosure");
    aliasGlobal(L, "isexecutorclosure", "checkclosure");
    aliasGlobal(L, "isexecutorclosure", "isourclosure");
  }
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
    aliasGlobal(L, "setclipboard", "setrbxclipboard");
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
    registerYieldableGlobal(L, u1Request, "request", u1HttpContinuation);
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
  if (hasGcApi(api_)) {
    // Hook registry table anchored in the executor environment table.
    const int base = api_.gettop ? api_.gettop(L) : 0;
    api_.getfield(L, kGlobalsIndex, kGenvKey);
    if (api_.type(L, -1) == kTypeTable) {
      api_.createtable(L, 0, 0);
      if (api_.topointer) g_hooksTable = const_cast<void*>(api_.topointer(L, -1));
      api_.setfield(L, -2, kHooksKey);
      api_.createtable(L, 0, 0);
      api_.setfield(L, -2, kHookTrampolinesKey);
      api_.createtable(L, 0, 0);
      api_.setfield(L, -2, kCallbacksKey);
      api_.createtable(L, 0, 0);
      api_.setfield(L, -2, kConnectionsKey);
      api_.createtable(L, 0, 0);
      api_.setfield(L, -2, kDrawingsKey);
      api_.createtable(L, 0, 0);
      api_.setfield(L, -2, kWebSocketsKey);
    }
    api_.settop(L, base);
    registerGlobal(L, u1GetGc, "getgc");
    registerGlobal(L, u1GetGco, "getgco");
    registerGlobal(L, u1GetInstances, "getinstances");
    registerGlobal(L, u1GetNilInstances, "getnilinstances");
    registerGlobal(L, u1GetScripts, "getscripts");
    registerGlobal(L, u1GetLoadedModules, "getloadedmodules");
    registerGlobal(L, u1GetRunningScripts, "getrunningscripts");
    registerGlobal(L, u1GetSenV, "getsenv");
    registerGlobal(L, u1GetScriptClosure, "getscriptclosure");
    aliasGlobal(L, "getscriptclosure", "getscriptfunction");
    registerGlobal(L, u1GetCallingScript, "getcallingscript");
    registerGlobal(L, u1GetReg, "getreg");
    registerGlobal(L, u1IsScriptable, "isscriptable");
    registerGlobal(L, u1SetScriptable, "setscriptable");
    registerGlobal(L, u1GetHiddenProperty, "gethiddenproperty");
    registerGlobal(L, u1SetHiddenProperty, "sethiddenproperty");
    registerGlobal(L, u1GetCallbackValue, "getcallbackvalue");
    registerGlobal(L, u1GetConnections, "getconnections");
    registerGlobal(L, u1FireSignal, "firesignal");
    registerGlobal(L, u1FireClickDetector, "fireclickdetector");
    registerGlobal(L, u1FireProximityPrompt, "fireproximityprompt");
    registerGlobal(L, u1QueueOnTeleport, "queue_on_teleport");
    aliasGlobal(L, "queue_on_teleport", "queueonteleport");
    registerGlobal(L, u1HookFunction, "hookfunction");
    aliasGlobal(L, "hookfunction", "replaceclosure");
    registerGlobal(L, u1RestoreFunction, "restorefunction");
    registerGlobal(L, u1HookMetamethod, "hookmetamethod");
    registerGlobal(L, u1GetNamecallMethod, "getnamecallmethod");
    registerGlobal(L, u1SetNamecallMethod, "setnamecallmethod");
    registerGlobal(L, u1CloneRef, "cloneref");
    registerGlobal(L, u1CompareInstances, "compareinstances");
    registerFunctionTable(L, "cache",
                          {{"iscached", u1CacheIsCached},
                           {"invalidate", u1CacheInvalidate},
                           {"replace", u1CacheReplace}});
    registerFunctionTable(L, "http",
                          {{"get", u1HttpGet}, {"post", u1HttpPost}, {"request", u1Request}});
    registerFunctionTable(L, "crypt",
                          {{"base64encode", u1CryptBase64Encode},
                           {"base64decode", u1CryptBase64Decode},
                           {"base64_encode", u1CryptBase64Encode},
                           {"base64_decode", u1CryptBase64Decode},
                           {"hash", u1CryptHash},
                           {"generatekey", u1CryptGenerateKey},
                           {"generatebytes", u1CryptGenerateBytes},
                           {"encrypt", u1CryptEncrypt},
                           {"decrypt", u1CryptDecrypt}});
    {
      const int top = g_api->gettop(L);
      g_api->getfield(L, kGlobalsIndex, "crypt");
      if (g_api->type(L, -1) == kTypeTable) {
        registerSubTable(L, "base64", {{"encode", u1CryptBase64Encode},
                                       {"decode", u1CryptBase64Decode}});
      }
      g_api->settop(L, top);
    }
    registerFunctionTable(L, "base64",
                          {{"encode", u1CryptBase64Encode}, {"decode", u1CryptBase64Decode}});
    registerGlobal(L, u1CryptBase64Encode, "base64_encode");
    registerGlobal(L, u1CryptBase64Decode, "base64_decode");
    registerGlobal(L, u1Lz4Compress, "lz4compress");
    registerGlobal(L, u1Lz4Decompress, "lz4decompress");
    registerGlobal(L, u1GetHui, "gethui");
    registerGlobal(L, u1ProtectGui, "protectgui");
    registerDrawingTable(L);
    registerGlobal(L, u1IsRenderObj, "isrenderobj");
    registerGlobal(L, u1GetRenderProperty, "getrenderproperty");
    registerGlobal(L, u1SetRenderProperty, "setrenderproperty");
    registerGlobal(L, u1ClearDrawCache, "cleardrawcache");
    registerWebSocketTable(L);
    installInstanceTracking(L);
    installInstanceIndexTracking(L);
    installSignalTracking(L);
  }
  registerUoTable(L);
  registerGlobal(L, u1GetFFlag, "getfflag");
  registerGlobal(L, u1SetFFlag, "setfflag");
  registerGlobal(L, u1SetFpsCap, "setfpscap");
  registerGlobal(L, u1RConsolePrint, "rconsoleprint");
  registerGlobal(L, u1RConsoleInfo, "rconsoleinfo");
  registerGlobal(L, u1RConsoleWarn, "rconsolewarn");
  registerGlobal(L, u1RConsoleErr, "rconsoleerr");
  registerGlobal(L, u1RConsoleClear, "rconsoleclear");
  registerGlobal(L, u1RConsoleName, "rconsolename");
  registerGlobal(L, u1RConsoleInput, "rconsoleinput");
  registerGlobal(L, u1ConsoleClear, "consoleclear");
  registerGlobal(L, u1MessageBox, "messagebox");
  registerGlobal(L, u1RConsoleCreate, "rconsolecreate");
  aliasGlobal(L, "rconsolecreate", "consolecreate");
  registerGlobal(L, u1RConsoleDestroy, "rconsoledestroy");
  aliasGlobal(L, "rconsoledestroy", "consoledestroy");
  aliasGlobal(L, "rconsolename", "rconsolesettitle");
  aliasGlobal(L, "rconsolename", "consolesettitle");
  aliasGlobal(L, "rconsoleinput", "consoleinput");
  aliasGlobal(L, "rconsoleprint", "consoleprint");
  registerGlobal(L, u1GetScriptHash, "getscripthash");
  registerGlobal(L, u1GetCustomAsset, "getcustomasset");
  registerGlobal(L, u1GetScriptBytecode, "getscriptbytecode");
  aliasGlobal(L, "getscriptbytecode", "dumpstring");
  installedState_ = globalState;
  return true;
}

bool LuauEnvironment::applyGlobalEnvironment(void* thread) {
  if (!globalEnvReady_ || !thread || !api_.getfield || !api_.setfenv) return false;
  State* L = static_cast<State*>(thread);
  api_.getfield(L, kGlobalsIndex, kGenvKey);
  return api_.setfenv(L, -2) != 0;
}

bool LuauEnvironment::storeEnvValue(void* thread, const char* key) {
  if (!globalEnvReady_ || !thread || !key || !api_.getfield || !api_.setfield ||
      !api_.insert || !api_.gettop || !api_.settop || !api_.type) {
    return false;
  }
  State* L = static_cast<State*>(thread);
  const int top = api_.gettop(L);                 // [value]
  api_.getfield(L, kGlobalsIndex, kGenvKey);      // [value, env]
  if (api_.type(L, -1) != kTypeTable) {
    api_.settop(L, top);
    return false;
  }
  api_.insert(L, top);                            // [env, value]
  api_.setfield(L, top, key);                     // env[key] = value
  api_.settop(L, top - 1);
  return true;
}

bool LuauEnvironment::spawnChunk(void* thread) {
  runnerPath_ = "inline";
  if (!thread || !globalEnvReady_ || !api_.getfield || !api_.pushvalue || !api_.call ||
      !api_.settop || !api_.gettop || !api_.type || !api_.remove) {
    return false;
  }
  State* L = static_cast<State*>(thread);
  const int top = api_.gettop(L);                 // [chunk]
  if (top < 1) return false;
  api_.getfield(L, kGlobalsIndex, kGenvKey);      // [chunk, env]
  if (api_.type(L, -1) != kTypeTable) {
    api_.settop(L, top);
    return false;
  }
  api_.getfield(L, -1, "task");                   // [chunk, env, task]
  if (api_.type(L, -1) != kTypeTable) {
    api_.settop(L, top);
    return false;
  }
  api_.getfield(L, -2, "__unitedone_runner");     // [chunk, env, task, runner]
  if (api_.type(L, -1) != kTypeFunction) {
    api_.settop(L, top);
    return false;
  }
  armRunner();
  // The chunk has to run on a thread the engine's scheduler owns so task.wait
  // yields back to the game. Try the executor's wrapped task.spawn, then the
  // engine's own task.spawn, then the defer variants (resumed at the end of
  // the current resumption cycle). The runner claims the armed execution once,
  // so a thread that starts later is a no-op, and the watchdog in
  // tickDeferredRunner runs the chunk inline when a queued thread never
  // starts.
  struct Attempt {
    bool real;
    const char* field;
    const char* label;
  };
  const Attempt attempts[] = {
      {false, "spawn", "spawn"},
      {true, "spawn", "engine-spawn"},
      {false, "defer", "defer"},
      {true, "defer", "engine-defer"},
  };
  for (const Attempt& attempt : attempts) {
    if (attempt.real) {
      api_.getfield(L, kGlobalsIndex, "task");    // [.., realtask]
      if (api_.type(L, -1) != kTypeTable) {
        api_.remove(L, -1);
        continue;
      }
      api_.getfield(L, -1, attempt.field);        // [.., realtask, fn]
      api_.remove(L, -2);                         // [.., fn]
    } else {
      api_.getfield(L, -2, attempt.field);        // [.., task, fn]
    }
    if (api_.type(L, -1) != kTypeFunction) {
      api_.remove(L, -1);
      continue;
    }
    api_.pushvalue(L, -2);                        // [.., fn, runner]
    api_.pushvalue(L, top);                       // [.., runner, chunk]
    api_.call(L, 2, 0);                           // fn(runner, chunk)
    if (runnerStarted()) {
      runnerPath_ = attempt.label;
      api_.settop(L, top);
      return true;
    }
    if (std::strcmp(attempt.field, "defer") == 0) {
      // Queued for the end of the resumption cycle: report success and let
      // the watchdog take over when the queued thread never starts.
      runnerPath_ = attempt.label;
      noteDeferredRunner(thread);
      api_.settop(L, top);
      return true;
    }
  }
  api_.settop(L, top);
  return false;
}

void LuauEnvironment::noteDeferredRunner(void* thread) {
  deferredThread_ = thread;
  deferredSince_ = std::chrono::steady_clock::now();
}

void LuauEnvironment::tickDeferredRunner() {
  if (!deferredThread_) return;
  if (runnerStarted()) {
    deferredThread_ = nullptr;
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  if (now - deferredSince_ < std::chrono::milliseconds(1500)) return;
  State* L = static_cast<State*>(deferredThread_);
  deferredThread_ = nullptr;
  consumeRunner();
  int status = -1;
  if (api_.pcall) {
    status = api_.pcall(L, 0, 0, 0);
  } else if (api_.resume) {
    status = api_.resume(L, nullptr, 0);
  } else {
    return;
  }
  if (!platform_.consoleWrite) return;
  std::string message = "[unitedone] queued script had not started; ran it inline";
  if (status != 0) {
    const char* text = api_.tolstring ? api_.tolstring(L, -1, nullptr) : nullptr;
    message += ": ";
    message += text && *text ? text : "error";
  }
  platform_.consoleWrite(message, status != 0 ? 3 : 1);
}

bool LuauEnvironment::canYieldHttp(State* L) const {
  if (!L || !api_.callyieldable || !api_.getfield || !api_.type || !api_.resume ||
      !api_.pushthread || !api_.rawseti) {
    return false;
  }
  if (!isExecutorThread(L)) return false;
  const int top = api_.gettop(L);
  api_.checkstack(L, 4);
  api_.getfield(L, kGlobalsIndex, "coroutine");
  bool ok = false;
  if (api_.type(L, -1) == kTypeTable) {
    api_.getfield(L, -1, "yield");
    ok = api_.type(L, -1) == kTypeFunction;
  }
  api_.settop(L, top);
  return ok;
}

bool LuauEnvironment::startHttpRequest(State* L, const HttpRequest& request, int kind) {
  if (!platform_.httpRequest) return false;
  if (!canYieldHttp(L)) return false;
  const int top = api_.gettop(L);
  api_.checkstack(L, 12);
  // Keep the suspended thread alive: the GC only knows Lua-side references.
  pushOrCreateEnvTable(L, kHttpThreadsKey, 8);
  const int tableIndex = api_.gettop(L);
  if (api_.type(L, tableIndex) != kTypeTable) {
    api_.settop(L, top);
    return false;
  }
  auto pending = std::make_shared<PendingHttp>();
  pending->thread = L;
  pending->kind = kind;
  pending->anchor = ++httpAnchorCounter_;
  api_.pushthread(L);
  api_.rawseti(L, tableIndex, pending->anchor);
  api_.settop(L, top);
  {
    std::lock_guard<std::mutex> lock(httpMutex_);
    pendingHttp_.push_back(pending);
  }
  std::function<bool(const HttpRequest&, HttpResponse&, std::string&)> handler =
      platform_.httpRequest;
  std::thread([handler, pending, request]() {
    HttpResponse response;
    std::string error;
    const bool ok = handler(request, response, error);
    std::lock_guard<std::mutex> lock(pending->mutex);
    pending->ok = ok;
    pending->status = response.status;
    pending->body = std::move(response.body);
    pending->error = std::move(error);
    pending->headers = std::move(response.headers);
    pending->done = true;
  }).detach();
  return true;
}

void LuauEnvironment::finishHttp(void* thread) {
  std::lock_guard<std::mutex> lock(httpMutex_);
  for (auto it = pendingHttp_.begin(); it != pendingHttp_.end(); ++it) {
    if ((*it)->thread == thread) {
      pendingHttp_.erase(it);
      break;
    }
  }
}

std::shared_ptr<LuauEnvironment::PendingHttp> LuauEnvironment::takeCompletedHttp(void* thread) {
  std::lock_guard<std::mutex> lock(httpMutex_);
  auto it = completedHttp_.find(thread);
  if (it == completedHttp_.end()) return nullptr;
  auto pending = it->second;
  completedHttp_.erase(it);
  return pending;
}

void LuauEnvironment::tickHttp() {
  if (httpTicking_ || !api_.resume) return;
  std::vector<std::shared_ptr<PendingHttp>> ready;
  {
    std::lock_guard<std::mutex> lock(httpMutex_);
    for (auto it = pendingHttp_.begin(); it != pendingHttp_.end();) {
      bool done = false;
      {
        std::lock_guard<std::mutex> guard((*it)->mutex);
        done = (*it)->done;
      }
      if (done) {
        ready.push_back(*it);
        it = pendingHttp_.erase(it);
      } else {
        ++it;
      }
    }
    for (const auto& pending : ready) completedHttp_[pending->thread] = pending;
  }
  if (ready.empty()) return;
  httpTicking_ = true;
  for (const auto& pending : ready) {
    State* L = static_cast<State*>(pending->thread);
    if (!L) continue;
    const int top = api_.gettop(L);
    api_.checkstack(L, 8);
    pushEnvTable(L, kHttpThreadsKey);
    if (api_.type(L, -1) == kTypeTable) {
      api_.pushnil(L);
      api_.rawseti(L, -2, pending->anchor);
    }
    api_.settop(L, top);
    const int status = api_.resume(L, nullptr, 0);
    if (status != 0 && status != 1) {
      const char* text = api_.tolstring ? api_.tolstring(L, -1, nullptr) : nullptr;
      if (platform_.consoleWrite) {
        platform_.consoleWrite(
            std::string("[unitedone] ") + (text && *text ? text : "script error"), 3);
      }
      api_.settop(L, 0);
    }
  }
  {
    std::lock_guard<std::mutex> lock(httpMutex_);
    for (const auto& pending : ready) completedHttp_.erase(pending->thread);
  }
  httpTicking_ = false;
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

uint64_t LuauEnvironment::protoCapabilityMask() const {
  if (protoCapabilities_ != 0) return protoCapabilities_;
  uint64_t mask = kScriptCapabilities;
  if (api_.identityCapabilities) {
    int32_t identity = 8;
    mask |= static_cast<uint64_t>(api_.identityCapabilities(&identity));
  }
  protoCapabilities_ = mask;
  return mask;
}

void LuauEnvironment::applyProtoCapabilities(void* proto) const {
  if (!proto) return;
  executorProtos_.insert(proto);
  protoCapabilityMask();
  writeField<void*>(proto, layout_.protoUserdata, &protoCapabilities_);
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
