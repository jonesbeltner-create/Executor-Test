#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "unitedone/export.hpp"

namespace unitedone {

class Game;

// Lightweight handle to a Roblox Instance in the target process.
class Instance {
 public:
  Instance() = default;
  Instance(const Game* game, uintptr_t address);

  bool valid() const { return game_ != nullptr && address_ != 0; }
  explicit operator bool() const { return valid(); }
  uintptr_t address() const { return address_; }
  const Game* game() const { return game_; }

  std::optional<std::string> name() const;
  std::optional<std::string> className() const;
  std::optional<Instance> parent() const;
  std::vector<Instance> children() const;
  std::vector<Instance> descendants() const;
  std::optional<Instance> findFirstChild(std::string_view name, bool recursive = false) const;
  std::optional<Instance> findFirstChildOfClass(std::string_view className,
                                                bool recursive = false) const;
  bool isA(std::string_view targetClass) const;
  bool isDescendantOf(const Instance& ancestor) const;

  // "Workspace.Model.Part" style path, useful for logs and UI trees.
  std::string path() const;

  bool operator==(const Instance& other) const {
    return game_ == other.game_ && address_ == other.address_;
  }
  bool operator!=(const Instance& other) const { return !(*this == other); }

 private:
  const Game* game_ = nullptr;
  uintptr_t address_ = 0;
};

}  // namespace unitedone
