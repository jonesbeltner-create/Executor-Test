#include "unitedone/luau.hpp"

#include "unitedone/game.hpp"

namespace unitedone {

namespace {

constexpr uintptr_t kGlobalFieldOffset = 0x20;

}  // namespace

LuauVm LuauVm::fromGame(const Game& game) {
  LuauVm vm;
  vm.game_ = &game;

  const auto bind = [&](auto& target, const char* name) {
    auto address = game.resolve(std::string("Luau.") + name);
    if (address) {
      target = reinterpret_cast<std::decay_t<decltype(target)>>(*address);
    } else {
      vm.missing_.emplace_back(name);
    }
  };

  // Core execution entry points.
  bind(vm.api_.newthread, "lua_newthread");
  bind(vm.api_.load, "luau_load");
  bind(vm.api_.resume, "lua_resume");
  bind(vm.api_.pcall, "lua_pcall");
  bind(vm.api_.error, "lua_error");
  bind(vm.api_.checkstack, "lua_checkstack");
  bind(vm.api_.pushthread, "lua_pushthread");
  bind(vm.api_.newstate, "lua_newstate");
  bind(vm.api_.tolstring, "luaL_tolstring");
  bind(vm.api_.settop, "lua_settop");
  bind(vm.api_.gettop, "lua_gettop");
  bind(vm.api_.rawrunprotected, "luaD_rawrunprotected");

  // Value / stack helpers for the executor environment bindings.
  bind(vm.api_.type, "lua_type");
  bind(vm.api_.tostring, "lua_tolstring");
  bind(vm.api_.tonumberx, "lua_tonumberx");
  bind(vm.api_.tointegerx, "lua_tointegerx");
  bind(vm.api_.toboolean, "lua_toboolean");
  bind(vm.api_.tocfunction, "lua_tocfunction");
  bind(vm.api_.topointer, "lua_topointer");
  bind(vm.api_.touserdata, "lua_touserdata");
  bind(vm.api_.tothread, "lua_tothread");
  bind(vm.api_.getreadonly, "lua_getreadonly");
  bind(vm.api_.setreadonly, "lua_setreadonly");
  bind(vm.api_.call, "lua_call");
  bind(vm.api_.insert, "lua_insert");
  bind(vm.api_.callyieldable, "lua_callyieldable");
  bind(vm.api_.clonefunction, "lua_clonefunction");
  bind(vm.api_.next, "lua_next");
  bind(vm.api_.getupvalue, "lua_getupvalue");
  bind(vm.api_.setupvalue, "lua_setupvalue");
  bind(vm.api_.newlclosure, "luaF_newLclosure");
  bind(vm.api_.newuserdatatagged, "lua_newuserdatatagged");
  bind(vm.api_.newudata, "luaS_newudata");
  bind(vm.api_.findupval, "luaF_findupval");
  bind(vm.api_.closeupvals, "luaF_close");
  bind(vm.api_.barrier, "luaC_barrier");
  bind(vm.api_.identityCapabilities, "IdentityCapabilities");
  bind(vm.api_.currentThreadContext, "CurrentThreadContext");
  bind(vm.api_.enterThreadContext, "EnterThreadContext");
  bind(vm.api_.leaveThreadContext, "LeaveThreadContext");
  bind(vm.api_.pushnil, "lua_pushnil");
  bind(vm.api_.pushnumber, "lua_pushnumber");
  bind(vm.api_.pushinteger, "lua_pushinteger");
  bind(vm.api_.pushlstring, "lua_pushlstring");
  bind(vm.api_.pushstring, "lua_pushstring");
  bind(vm.api_.pushcclosurek, "lua_pushcclosurek");
  bind(vm.api_.pushboolean, "lua_pushboolean");
  bind(vm.api_.pushvalue, "lua_pushvalue");
  bind(vm.api_.createtable, "lua_createtable");
  bind(vm.api_.getfield, "lua_getfield");
  bind(vm.api_.setfield, "lua_setfield");
  bind(vm.api_.rawget, "lua_rawget");
  bind(vm.api_.rawset, "lua_rawset");
  bind(vm.api_.rawgeti, "lua_rawgeti");
  bind(vm.api_.rawseti, "lua_rawseti");
  bind(vm.api_.getmetatable, "lua_getmetatable");
  bind(vm.api_.setmetatable, "lua_setmetatable");
  bind(vm.api_.getfenv, "lua_getfenv");
  bind(vm.api_.setfenv, "lua_setfenv");
  bind(vm.api_.remove, "lua_remove");
  bind(vm.api_.replace, "lua_replace");

  // luaL_* helpers.
  bind(vm.api_.errorl, "luaL_errorL");
  bind(vm.api_.argerrorl, "luaL_argerrorL");
  bind(vm.api_.typeerrorl, "luaL_typeerrorL");
  bind(vm.api_.checklstring, "luaL_checklstring");
  bind(vm.api_.checknumber, "luaL_checknumber");
  bind(vm.api_.checkinteger, "luaL_checkinteger");
  bind(vm.api_.checktype, "luaL_checktype");
  bind(vm.api_.checkany, "luaL_checkany");
  bind(vm.api_.checkstackl, "luaL_checkstack");
  bind(vm.api_.optinteger, "luaL_optinteger");
  bind(vm.api_.optlstring, "luaL_optlstring");
  bind(vm.api_.getmetafield, "luaL_getmetafield");
  bind(vm.api_.newmetatable, "luaL_newmetatable");
  bind(vm.api_.typename_, "luaL_typename");
  bind(vm.api_.where, "luaL_where");

  if (auto offset = game.field("Luau.CallbacksPostResume")) {
    vm.postResumeOffset_ = *offset;
  }

  const auto layoutField = [&](uint64_t& target, const char* name) {
    if (auto value = game.field(std::string("Luau.") + name)) target = *value;
  };
  layoutField(vm.layout_.closureProto, "ClosureProto");
  layoutField(vm.layout_.closureEnv, "ClosureEnv");
  layoutField(vm.layout_.closureUpvalues, "ClosureUpvalues");
  layoutField(vm.layout_.closureContinuation, "ClosureContinuation");
  layoutField(vm.layout_.closureFunction, "ClosureFunction");
  layoutField(vm.layout_.closureIsC, "ClosureIsC");
  layoutField(vm.layout_.closureNupvalues, "ClosureNupvalues");
  layoutField(vm.layout_.closurePreload, "ClosurePreload");
  layoutField(vm.layout_.protoConstants, "ProtoConstants");
  layoutField(vm.layout_.protoConstantCount, "ProtoConstantCount");
  layoutField(vm.layout_.protoProtos, "ProtoProtos");
  layoutField(vm.layout_.protoProtoCount, "ProtoProtoCount");
  layoutField(vm.layout_.protoNups, "ProtoNups");
  layoutField(vm.layout_.protoNumParams, "ProtoNumParams");
  layoutField(vm.layout_.protoIsVararg, "ProtoIsVararg");
  layoutField(vm.layout_.protoDebugName, "ProtoDebugName");
  layoutField(vm.layout_.protoUserdata, "ProtoUserdata");
  layoutField(vm.layout_.stateGlobal, "StateGlobal");
  layoutField(vm.layout_.stateGlobalsTable, "StateGlobalsTable");
  layoutField(vm.layout_.stateRegistry, "StateRegistry");
  layoutField(vm.layout_.stateNamecall, "StateNamecall");
  layoutField(vm.layout_.globalStateUdataDirect, "GlobalStateUdataDirect");
  layoutField(vm.layout_.udataDirectStride, "UdataDirectStride");
  layoutField(vm.layout_.udataDirectIndexTm, "UdataDirectIndexTm");
  layoutField(vm.layout_.udataDirectNewindexTm, "UdataDirectNewindexTm");
  layoutField(vm.layout_.udataDirectNamecallTm, "UdataDirectNamecallTm");
  layoutField(vm.layout_.udataDirectIndex, "UdataDirectIndex");
  layoutField(vm.layout_.udataDirectNewindex, "UdataDirectNewindex");
  layoutField(vm.layout_.udataDirectNamecall, "UdataDirectNamecall");
  layoutField(vm.layout_.globalStatePages, "GlobalStatePages");
  layoutField(vm.layout_.globalStateLargePages, "GlobalStateLargePages");
  layoutField(vm.layout_.gcPageNext, "GcPageNext");
  layoutField(vm.layout_.gcPageLimit, "GcPageLimit");
  layoutField(vm.layout_.gcPageStride, "GcPageStride");
  layoutField(vm.layout_.gcPageOffset, "GcPageOffset");
  layoutField(vm.layout_.gcPageCount, "GcPageCount");
  layoutField(vm.layout_.gcPageKind, "GcPageKind");
  layoutField(vm.layout_.gcPageData, "GcPageData");
  layoutField(vm.layout_.gcHeaderSize, "GcHeaderSize");
  layoutField(vm.layout_.gcObjectTag, "GcObjectTag");
  layoutField(vm.layout_.gcUserdataMetatable, "GcUserdataMetatable");
  layoutField(vm.layout_.instanceUserdataTag, "InstanceUserdataTag");
  layoutField(vm.layout_.instanceClassDescriptor, "InstanceClassDescriptor");
  layoutField(vm.layout_.classDescriptorName, "ClassDescriptorName");
  layoutField(vm.layout_.classDescriptorProperties, "ClassDescriptorProperties");
  layoutField(vm.layout_.propertyEntrySize, "PropertyEntrySize");
  layoutField(vm.layout_.propertyDescriptorName, "PropertyDescriptorName");
  layoutField(vm.layout_.propertyDescriptorFlags, "PropertyDescriptorFlags");
  layoutField(vm.layout_.propertyScriptableBit, "PropertyScriptableBit");
  layoutField(vm.layout_.nameLength, "NameLength");
  layoutField(vm.layout_.instanceName, "InstanceName");
  layoutField(vm.layout_.instanceParent, "InstanceParent");
  layoutField(vm.layout_.protoSource, "ProtoSource");
  if (auto value = game.field("Scripts.LocalBytecode")) {
    vm.layout_.scriptsLocalBytecode = *value;
  }
  if (auto value = game.field("Scripts.ModuleBytecode")) {
    vm.layout_.scriptsModuleBytecode = *value;
  }
  if (auto value = game.field("Bytecode.Pointer")) vm.layout_.bytecodePointer = *value;
  if (auto value = game.field("Bytecode.Size")) vm.layout_.bytecodeSize = *value;
  layoutField(vm.layout_.tvalueTag, "TValueTag");
  layoutField(vm.layout_.tvalueSize, "TValueSize");
  layoutField(vm.layout_.tstringData, "TStringData");
  layoutField(vm.layout_.tstringLength, "TStringLength");
  layoutField(vm.layout_.stateTop, "StateTop");
  layoutField(vm.layout_.stateBase, "StateBase");
  layoutField(vm.layout_.stateCi, "StateCi");
  layoutField(vm.layout_.stateBaseCi, "StateBaseCi");
  layoutField(vm.layout_.callInfoSize, "CallInfoSize");
  layoutField(vm.layout_.callInfoFunc, "CallInfoFunc");
  layoutField(vm.layout_.stateThreadData, "StateThreadData");
  layoutField(vm.layout_.threadDataIdentity, "ThreadDataIdentity");
  layoutField(vm.layout_.threadDataCapabilities, "ThreadDataCapabilities");
  layoutField(vm.layout_.threadContextState, "ThreadContextState");

  return vm;
}

bool LuauVm::isInProcess() const {
  return game_ && game_->process().isSelf();
}

std::optional<uintptr_t> LuauVm::resolve(std::string_view path) const {
  return game_ ? game_->resolve(path) : std::nullopt;
}

std::vector<std::string> LuauVm::invalidEntryPoints() const {
  std::vector<std::string> invalid;
  if (!game_) return invalid;
  const auto check = [&](const char* name, auto pointer) {
    const uintptr_t address = reinterpret_cast<uintptr_t>(pointer);
    if (address == 0) return;
    if (!game_->isExecutableAddress(address)) invalid.emplace_back(name);
  };
  check("lua_newthread", api_.newthread);
  check("luau_load", api_.load);
  check("lua_resume", api_.resume);
  check("lua_pcall", api_.pcall);
  check("lua_error", api_.error);
  check("lua_checkstack", api_.checkstack);
  check("lua_pushthread", api_.pushthread);
  check("lua_newstate", api_.newstate);
  check("luaL_tolstring", api_.tolstring);
  check("lua_settop", api_.settop);
  check("lua_gettop", api_.gettop);
  check("luaD_rawrunprotected", api_.rawrunprotected);
  check("lua_type", api_.type);
  check("lua_tolstring", api_.tostring);
  check("lua_tonumberx", api_.tonumberx);
  check("lua_tointegerx", api_.tointegerx);
  check("lua_toboolean", api_.toboolean);
  check("lua_tocfunction", api_.tocfunction);
  check("lua_topointer", api_.topointer);
  check("lua_touserdata", api_.touserdata);
  check("lua_tothread", api_.tothread);
  check("lua_getreadonly", api_.getreadonly);
  check("lua_setreadonly", api_.setreadonly);
  check("lua_call", api_.call);
  check("lua_insert", api_.insert);
  check("lua_callyieldable", api_.callyieldable);
  check("lua_clonefunction", api_.clonefunction);
  check("lua_next", api_.next);
  check("lua_getupvalue", api_.getupvalue);
  check("lua_setupvalue", api_.setupvalue);
  check("luaF_newLclosure", api_.newlclosure);
  check("luaF_findupval", api_.findupval);
  check("luaF_close", api_.closeupvals);
  check("luaC_barrier", api_.barrier);
  check("IdentityCapabilities", api_.identityCapabilities);
  check("CurrentThreadContext", api_.currentThreadContext);
  check("EnterThreadContext", api_.enterThreadContext);
  check("LeaveThreadContext", api_.leaveThreadContext);
  check("lua_pushnil", api_.pushnil);
  check("lua_pushnumber", api_.pushnumber);
  check("lua_pushinteger", api_.pushinteger);
  check("lua_pushlstring", api_.pushlstring);
  check("lua_pushstring", api_.pushstring);
  check("lua_pushcclosurek", api_.pushcclosurek);
  check("lua_pushboolean", api_.pushboolean);
  check("lua_pushvalue", api_.pushvalue);
  check("lua_createtable", api_.createtable);
  check("lua_getfield", api_.getfield);
  check("lua_setfield", api_.setfield);
  check("lua_rawget", api_.rawget);
  check("lua_rawset", api_.rawset);
  check("lua_rawgeti", api_.rawgeti);
  check("lua_rawseti", api_.rawseti);
  check("lua_getmetatable", api_.getmetatable);
  check("lua_setmetatable", api_.setmetatable);
  check("lua_getfenv", api_.getfenv);
  check("lua_setfenv", api_.setfenv);
  check("lua_remove", api_.remove);
  check("lua_replace", api_.replace);
  check("luaL_errorL", api_.errorl);
  check("luaL_argerrorL", api_.argerrorl);
  check("luaL_typeerrorL", api_.typeerrorl);
  check("luaL_checklstring", api_.checklstring);
  check("luaL_checknumber", api_.checknumber);
  check("luaL_checkinteger", api_.checkinteger);
  check("luaL_checktype", api_.checktype);
  check("luaL_checkany", api_.checkany);
  check("luaL_checkstack", api_.checkstackl);
  check("luaL_optinteger", api_.optinteger);
  check("luaL_optlstring", api_.optlstring);
  check("luaL_getmetafield", api_.getmetafield);
  check("luaL_newmetatable", api_.newmetatable);
  check("luaL_typename", api_.typename_);
  check("luaL_where", api_.where);
  return invalid;
}

std::optional<uintptr_t> LuauVm::writableSlot(State* globalState, uint64_t offset) const {
  if (!game_ || !globalState || offset == 0) return std::nullopt;
  const Process& process = game_->process();
  // `globalState` is the main lua_State; its embedded global_State (the base
  // all callback offsets are relative to) is L->global at L+0x20 (L+0x90 on
  // 2.751.1608).
  auto global = process.read<uintptr_t>(reinterpret_cast<uintptr_t>(globalState) + kGlobalFieldOffset);
  if (!global || *global == 0) return std::nullopt;
  const uintptr_t slot = static_cast<uintptr_t>(*global) + static_cast<uintptr_t>(offset);
  if (!process.isWritable(slot, sizeof(uintptr_t))) return std::nullopt;
  return slot;
}

std::optional<LuauVm::State*> LuauVm::globalState() const {
  if (!game_) return std::nullopt;
  const Process& process = game_->process();

  if (auto context = game_->scriptContext()) {
    if (auto offset = game_->field("ScriptContext.GlobalState")) {
      if (auto state = process.readPointer(*context + static_cast<uintptr_t>(*offset))) {
        if (*state != 0 && process.isReadable(*state, 1)) return reinterpret_cast<State*>(*state);
      }
    }
    // iOS builds store the lua_State* XOR-obfuscated with the low 32 bits of
    // the field address: [ctx+off] = (lo32(L) ^ key) | ((hi32(L) ^ key) << 32).
    if (auto offset = game_->field("ScriptContext.GlobalStateXor")) {
      const uintptr_t fieldAddress = *context + static_cast<uintptr_t>(*offset);
      if (auto raw = process.read<uint64_t>(fieldAddress)) {
        const uint32_t key = static_cast<uint32_t>(fieldAddress);
        const uint64_t low = static_cast<uint32_t>(*raw) ^ key;
        const uint64_t high = static_cast<uint32_t>(*raw >> 32) ^ key;
        const uintptr_t state = static_cast<uintptr_t>(low | (high << 32));
        if (state != 0 && (state & 7u) == 0 && process.isReadable(state, 0x88)) {
          if (auto tag = process.read<uint8_t>(state); tag && *tag == 9) {
            return reinterpret_cast<State*>(state);
          }
        }
      }
    }
  }
  if (auto dataModel = game_->dataModel()) {
    if (auto offset = game_->field("DataModel.GlobalState")) {
      if (auto state = process.readPointer(*dataModel + static_cast<uintptr_t>(*offset))) {
        if (*state != 0 && process.isReadable(*state, 1)) return reinterpret_cast<State*>(*state);
      }
    }
  }
  return std::nullopt;
}

}  // namespace unitedone
