#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "unitedone/export.hpp"

namespace unitedone {

class Game;

// Fast-flag access. Function pointers are resolved from the offset table;
// getBool/setBool call them directly and therefore only work when UnitedOne
// runs inside the game process (SelfProcess).
class FFlags {
 public:
  explicit FFlags(const Game* game);

  bool valid() const { return game_ != nullptr; }
  std::optional<uintptr_t> getFFlagFunction() const;
  std::optional<uintptr_t> setFFlagFunction() const;
  std::optional<uintptr_t> registryAddress() const;

  // Uses the common `bool GetFFlag(const char*)` / `void SetFFlag(const char*, bool)`
  // convention of this dump family.
  std::optional<bool> getBool(std::string_view flag) const;
  bool setBool(std::string_view flag, bool value) const;

 private:
  const Game* game_ = nullptr;
};

}  // namespace unitedone
