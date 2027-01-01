#include "unitedone/fflags.hpp"

#include <string>
#include <vector>

#include "unitedone/game.hpp"
#include "unitedone/platform.hpp"

namespace unitedone {

namespace {

// libc++ std::string ABI (2.751.1608 RobloxLib is built with libc++):
//   std::string (*normalize)(const std::string* name)
//   bool (*lookup)(const std::string* name, std::string* out, int includeUnset)
//   bool (*setOverride)(const std::string* name, const std::string* value,
//                       int type, uintptr_t filter, uintptr_t apply)
// lookup's third argument 1 skips the "FFlag-only" type filter so every value
// type (bool, int, string) can be read; setOverride's type 0x7f lets the
// value object accept any type.
using NormalizeFn = std::string (*)(const std::string*);
using LookupFn = bool (*)(const std::string*, std::string*, int);
using SetOverrideFn = bool (*)(const std::string*, const std::string*, int, uintptr_t,
                               uintptr_t);

constexpr int kLookupAnyType = 1;
constexpr int kSetOverrideAnyType = 0x7f;

std::vector<std::string_view> flagCandidates(std::string_view name) {
  std::vector<std::string_view> candidates;
  candidates.push_back(name);
  static constexpr std::string_view kPrefixes[] = {
      "DFFlag",   "FFlag",   "DFInt",      "FInt",      "DFString", "FString",
      "DFDouble", "FDouble", "DFNumber",   "FNumber",   "DFVariable", "FVariable"};
  for (std::string_view prefix : kPrefixes) {
    if (name.size() > prefix.size() && name.substr(0, prefix.size()) == prefix) {
      candidates.push_back(name.substr(prefix.size()));
      break;
    }
  }
  return candidates;
}

template <typename Fn>
std::optional<Fn> resolveFunction(const Game* game, const char* path) {
  if (!game) return std::nullopt;
  auto address = game->resolve(path);
  if (!address || !game->isExecutableAddress(*address)) return std::nullopt;
  return reinterpret_cast<Fn>(makeFunctionPointer(*address));
}

}  // namespace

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

std::optional<std::string> FFlags::getValue(std::string_view flag) const {
  if (!game_ || !game_->process().isSelf()) return std::nullopt;
  auto registry = registryAddress();
  if (!registry) return std::nullopt;
  auto registryObject = game_->process().readPointer(*registry);
  if (!registryObject || *registryObject == 0) return std::nullopt;
  auto normalizeOptional = resolveFunction<NormalizeFn>(game_, "FFlags.Normalize");
  auto lookupOptional = resolveFunction<LookupFn>(game_, "FFlags.Lookup");
  if (!normalizeOptional || !lookupOptional) return std::nullopt;
  NormalizeFn normalize = *normalizeOptional;
  LookupFn lookup = *lookupOptional;
  for (std::string_view candidate : flagCandidates(flag)) {
    std::string name(candidate);
    std::string canonical = normalize(&name);
    std::string value;
    if (lookup(&canonical, &value, kLookupAnyType)) return value;
  }
  return std::nullopt;
}

bool FFlags::setValue(std::string_view flag, std::string_view value) const {
  if (!game_ || !game_->process().isSelf()) return false;
  auto registry = registryAddress();
  if (!registry) return false;
  auto registryObject = game_->process().readPointer(*registry);
  if (!registryObject || *registryObject == 0) return false;
  auto normalizeOptional = resolveFunction<NormalizeFn>(game_, "FFlags.Normalize");
  auto lookupOptional = resolveFunction<LookupFn>(game_, "FFlags.Lookup");
  auto setOverrideOptional = resolveFunction<SetOverrideFn>(game_, "FFlags.SetOverride");
  if (!normalizeOptional || !lookupOptional || !setOverrideOptional) return false;
  NormalizeFn normalize = *normalizeOptional;
  LookupFn lookup = *lookupOptional;
  SetOverrideFn setOverride = *setOverrideOptional;
  for (std::string_view candidate : flagCandidates(flag)) {
    std::string name(candidate);
    std::string canonical = normalize(&name);
    std::string existing;
    if (!lookup(&canonical, &existing, kLookupAnyType)) continue;
    std::string newValue(value);
    return setOverride(&canonical, &newValue, kSetOverrideAnyType, 0, 0);
  }
  return false;
}

std::optional<bool> FFlags::getBool(std::string_view flag) const {
  auto value = getValue(flag);
  if (!value) return std::nullopt;
  return *value == "true";
}

bool FFlags::setBool(std::string_view flag, bool value) const {
  return setValue(flag, value ? "true" : "false");
}

}  // namespace unitedone
