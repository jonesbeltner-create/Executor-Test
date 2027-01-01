#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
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

  // Offsets of the 0.751 object layouts the debug helpers walk (Closure ->
  // Proto -> constants/protos, TString, TValue, lua_State stack). Every field
  // is overridable through the "Luau.<Name>" offset set entries; the defaults
  // are the 2.751.1608 build (see docs/IOS_REVERSING_NOTES.md).
  struct Layout {
    uint64_t closureProto = 0x18;        // Closure.l.p (Proto*)
    uint64_t closureEnv = 0x10;          // Closure.env (Table*)
    uint64_t closureUpvalues = 0x20;     // Closure.l.uprefs (TValue[])
    uint64_t closureContinuation = 0x20; // Closure.c.cont (C closures)
    uint64_t closureFunction = 0x28;     // Closure.c.f (C closures)
    uint64_t closureIsC = 5;             // Closure.isC
    uint64_t closureNupvalues = 6;       // Closure.nupvalues
    uint64_t closurePreload = 4;         // Closure.preload
    uint64_t protoConstants = 0x48;      // Proto.k (TValue*)
    uint64_t protoConstantCount = 0xa4;  // Proto.sizek (int)
    uint64_t protoProtos = 0x18;         // Proto.p (Proto**)
    uint64_t protoProtoCount = 0xb4;     // Proto.sizep (int)
    uint64_t protoNups = 5;              // Proto.nups
    uint64_t protoNumParams = 7;         // Proto.numparams
    uint64_t protoIsVararg = 3;          // Proto.is_vararg
    uint64_t protoDebugName = 0x40;      // Proto.debugname (TString*)
    uint64_t protoUserdata = 0x70;       // Proto.userdata (capability mask*)
    uint64_t tvalueTag = 0xc;            // TValue.tt (int)
    uint64_t tvalueSize = 16;            // sizeof(TValue)
    uint64_t tstringData = 0x18;         // TString.data
    uint64_t tstringLength = 0x14;       // TString.len (int)
    uint64_t stateTop = 0x18;            // lua_State.top (StkId)
    uint64_t stateBase = 0x30;           // lua_State.base (StkId)
    uint64_t stateCi = 0x40;             // lua_State.ci (CallInfo*)
    uint64_t stateBaseCi = 0x80;         // lua_State.base_ci (CallInfo*)
    uint64_t callInfoSize = 0x30;        // sizeof(CallInfo)
    uint64_t callInfoBase = 0;           // CallInfo.base (StkId)
    uint64_t callInfoFunc = 8;           // CallInfo.func (StkId)
    // Thread identity: lua_State.threaddata (L+0x10, lua_getthreaddata) holds
    // the 0xb8-byte Roblox thread object: a 24-byte context at +0x58 (int
    // identity, int pad, int64 asset id, int64 field) and the 64-bit
    // capability mask at +0x80. The OS thread's security context (per-thread
    // storage returned by lua_getthreadcontext) mirrors them: identity at +0,
    // capabilities at +0x28 and the running lua_State* at +0x18.
    uint64_t stateThreadData = 0x10;         // lua_State.threaddata (void*)
    uint64_t threadDataIdentity = 0x58;      // thread data identity (int)
    uint64_t threadDataCapabilities = 0x80;  // thread data capabilities (uint64)
    uint64_t threadContextState = 0x18;      // security context lua_State* field
    // Page-based GC heap and object headers (luaM_visitgco / luaS_newudata).
    // global_State keeps the GC page lists at +0x1b8 and +0x4b0; each page is
    // a 16-byte-stride header followed by fixed-size GCObject slots:
    //   +0x08 next page, +0x20 slot limit, +0x24 stride, +0x30 slot offset,
    //   +0x34 live count, +0x38 kind (1 = external data pointer at +0x40),
    //   +0x40 inline data.
    // A GCObject header is 0x10 bytes: tt at +0, marked at +2, userdata tag
    // at +3, payload size (userdata) at +4, metatable / gclist at +8, payload
    // at +0x10.
    uint64_t stateGlobal = 0x20;             // lua_State.global (global_State*)
    uint64_t stateGlobalsTable = 0x70;       // lua_State.gt (globals Table*)
    uint64_t stateRegistry = 0x1e8;          // global_State.mainthread (lua_getregistry)
    uint64_t stateNamecall = 0x68;           // lua_State.namecall (TString*)
    // Direct userdata access table (lua_registeruserdatadirectaccess):
    // global_State.udatadirect[tag] is 0x48 bytes: three cached metamethod
    // TValues (__index, __newindex, __namecall) followed by the three direct
    // handler pointers the VM calls instead of a normal metamethod lookup.
    uint64_t globalStateUdataDirect = 0x930;
    uint64_t udataDirectStride = 0x48;
    uint64_t udataDirectIndexTm = 0x00;
    uint64_t udataDirectNewindexTm = 0x10;
    uint64_t udataDirectNamecallTm = 0x20;
    uint64_t udataDirectIndex = 0x30;
    uint64_t udataDirectNewindex = 0x38;
    uint64_t udataDirectNamecall = 0x40;
    uint64_t globalStatePages = 0x1b8;       // global_State GC page list head
    uint64_t globalStateLargePages = 0x4b0;  // global_State large page list head
    uint64_t gcPageNext = 8;
    uint64_t gcPageLimit = 0x20;
    uint64_t gcPageStride = 0x24;
    uint64_t gcPageOffset = 0x30;
    uint64_t gcPageCount = 0x34;
    uint64_t gcPageKind = 0x38;
    uint64_t gcPageData = 0x40;
    uint64_t gcHeaderSize = 0x10;
    uint64_t gcObjectTag = 3;
    uint64_t gcUserdataMetatable = 8;
    uint64_t instanceUserdataTag = 52;       // Instance userdata tag (0x34)
    uint64_t instanceClassDescriptor = 0x18;
    uint64_t classDescriptorName = 8;
    uint64_t classDescriptorProperties = 0x40;  // {ptr, count, cap} of 16-byte entries
    uint64_t propertyEntrySize = 16;            // sizeof(ClassDescriptor property entry)
    uint64_t propertyDescriptorName = 8;        // PropertyDescriptor.name (Name*)
    uint64_t propertyDescriptorFlags = 0xb2;    // PropertyDescriptor bit flags byte
    uint64_t propertyScriptableBit = 0x10;      // Scriptable bit inside propertyDescriptorFlags
    uint64_t nameLength = 0x17;                 // Name length byte (0x80 = heap string)
    uint64_t instanceName = 0x68;
    uint64_t instanceParent = 0x60;
    uint64_t protoSource = 0x68;
    // Script bytecode: a LocalScript instance + scriptsLocalBytecode (or a
    // ModuleScript instance + scriptsModuleBytecode) holds a Bytecode object
    // whose encrypted blob sits at bytecodePointer with bytecodeSize bytes.
    uint64_t scriptsLocalBytecode = 0x168;
    uint64_t scriptsModuleBytecode = 0x110;
    uint64_t bytecodePointer = 0x18;
    uint64_t bytecodeSize = 0x20;
  };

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
    // Internal GC/closure helpers used by debug.getproto(s).
    void* (*newlclosure)(State*, int, void*, void*) = nullptr;  // luaF_newLclosure
    void* (*newuserdatatagged)(State*, size_t, int) = nullptr;  // lua_newuserdatatagged
    void* (*newudata)(State*, size_t, int) = nullptr;           // luaS_newudata
    void* (*findupval)(State*, void*) = nullptr;                // luaF_findupval
    void (*closeupvals)(State*, void*) = nullptr;               // luaF_close
    void (*barrier)(State*, void*, void*) = nullptr;            // luaC_barrier
    // Thread identity / security context helpers (Roblox Luau fork).
    // identityCapabilities reads the int identity at [context] and returns the
    // capability mask Roblox grants that identity (0 outside 1..13).
    int64_t (*identityCapabilities)(const void* context) = nullptr;
    // currentThreadContext returns the calling OS thread's security context
    // object (identity +0, capabilities +0x28, running lua_State* +0x18).
    void* (*currentThreadContext)() = nullptr;
    // enterThreadContext snapshots the OS thread's security context into
    // `snapshot` (0x38 bytes) and applies the thread data context of `thread`;
    // leaveThreadContext restores the snapshot.
    void (*enterThreadContext)(void* snapshot, State* thread) = nullptr;
    void (*leaveThreadContext)(void* snapshot) = nullptr;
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
  const Game* game() const { return game_; }
  // Resolves an offset path (e.g. "FFlags.Registry") against the game.
  std::optional<uintptr_t> resolve(std::string_view path) const;
  const Api& api() const { return api_; }
  const Layout& layout() const { return layout_; }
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
  Layout layout_{};
  std::vector<std::string> missing_;
  uint64_t postResumeOffset_ = 0;
};

}  // namespace unitedone
