#include "unitedone/luau.hpp"

#include "unitedone/game.hpp"

namespace unitedone {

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
  bind(vm.api_.rawrunprotected, "luaD_rawrunprotected");
  return vm;
}

bool LuauVm::isInProcess() const {
  return game_ && game_->process().isSelf();
}

std::vector<std::string> LuauVm::invalidEntryPoints() const {
  std::vector<std::string> invalid;
  if (!game_) return invalid;
  const auto check = [&](const char* name, uintptr_t address) {
    if (address == 0) return;
    if (!game_->isExecutableAddress(address)) invalid.emplace_back(name);
  };
  check("lua_newthread", reinterpret_cast<uintptr_t>(api_.newthread));
  check("luau_load", reinterpret_cast<uintptr_t>(api_.load));
  check("lua_resume", reinterpret_cast<uintptr_t>(api_.resume));
  check("lua_pcall", reinterpret_cast<uintptr_t>(api_.pcall));
  check("lua_error", reinterpret_cast<uintptr_t>(api_.error));
  check("lua_checkstack", reinterpret_cast<uintptr_t>(api_.checkstack));
  check("lua_pushthread", reinterpret_cast<uintptr_t>(api_.pushthread));
  check("lua_newstate", reinterpret_cast<uintptr_t>(api_.newstate));
  check("luaL_tolstring", reinterpret_cast<uintptr_t>(api_.tolstring));
  check("lua_settop", reinterpret_cast<uintptr_t>(api_.settop));
  check("luaD_rawrunprotected", reinterpret_cast<uintptr_t>(api_.rawrunprotected));
  return invalid;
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
