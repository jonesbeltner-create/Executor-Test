#include "unitedone/fflags.hpp"

#include <string>

#include "unitedone/game.hpp"

namespace unitedone {

FFlags::FFlags(const Game* game) : game_(game) {}

std::optional<uintptr_t> FFlags::getFFlagFunction() const {
  return game_ ? game_->resolve("FFlags.GetFFlag") : std::nullopt;
}

std::optional<uintptr_t> FFlags::setFFlagFunction() const {
  return game_ ? game_->resolve("FFlags.SetFFlag") : std::nullopt;
}

std::optional<uintptr_t> FFlags::registryAddress() const {
  return game_ ? game_->resolve("FFlags.Registry") : std::nullopt;
}

std::optional<bool> FFlags::getBool(std::string_view flag) const {
  if (!game_ || !game_->process().isSelf()) return std::nullopt;
  auto function = getFFlagFunction();
  if (!function || !game_->isExecutableAddress(*function)) return std::nullopt;
  using GetFn = bool (*)(const char*);
  const std::string name(flag);
  return reinterpret_cast<GetFn>(*function)(name.c_str());
}

bool FFlags::setBool(std::string_view flag, bool value) const {
  if (!game_ || !game_->process().isSelf()) return false;
  auto function = setFFlagFunction();
  if (!function || !game_->isExecutableAddress(*function)) return false;
  using SetFn = void (*)(const char*, bool);
  const std::string name(flag);
  reinterpret_cast<SetFn>(*function)(name.c_str(), value);
  return true;
}

}  // namespace unitedone
