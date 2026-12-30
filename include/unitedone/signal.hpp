#pragma once

#include <cstdint>
#include <vector>

#include "unitedone/export.hpp"

namespace unitedone {

class Game;

struct ConnectionInfo {
  uintptr_t connection = 0;
  uintptr_t slot = 0;
  bool enabled = false;
  bool isOnce = false;
  bool disconnected = false;
  uintptr_t luaThread = 0;
  uint32_t functionRefId = 0;
  uint32_t luaThreadRefId = 0;
};

// Read-only introspection of Roblox signal connection lists (the foundation
// for getconnections / firesignal / hookmetamethod in the Luau environment).
class SignalInspector {
 public:
  static std::vector<ConnectionInfo> connections(const Game& game, uintptr_t signal);
  static size_t connectionCount(const Game& game, uintptr_t signal);
};

}  // namespace unitedone
