#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "unitedone/export.hpp"

namespace unitedone {

class Game;

// Fast-flag access through the engine's FFlag registry. The registry object
// lives at [mainBase + FFlags.Registry]; flag values are read with the
// engine's lookup helper (FFlags.Lookup) and written with its override setter
// (FFlags.SetOverride), both of which lock the registry internally. All calls
// happen in-process (SelfProcess).
class FFlags {
 public:
  explicit FFlags(const Game* game);

  bool valid() const { return game_ != nullptr; }
  std::optional<uintptr_t> getFFlagFunction() const;
  std::optional<uintptr_t> setFFlagFunction() const;
  std::optional<uintptr_t> registryAddress() const;

  // Boolean view (FFlag-style flags): true when the value string is "true".
  std::optional<bool> getBool(std::string_view flag) const;
  bool setBool(std::string_view flag, bool value) const;

  // String value of any flag in the registry (FFlag/FInt/FString and
  // FVariable-backed flags). Legacy names are normalized with the engine's
  // FFlags.Normalize helper and the Roblox type prefixes (DFFlag, FFlag,
  // DFInt, FInt, DFString, FString, ...) are stripped when the bare name is
  // the registered one.
  std::optional<std::string> getValue(std::string_view flag) const;
  // Writes a flag override through the engine's own setter so the flag's value
  // object converts and stores the string in place. Returns false when the
  // flag does not exist or the offset set lacks the entry points.
  bool setValue(std::string_view flag, std::string_view value) const;

 private:
  const Game* game_ = nullptr;
};

}  // namespace unitedone
