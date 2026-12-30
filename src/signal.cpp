#include "unitedone/signal.hpp"

#include <algorithm>

#include "unitedone/game.hpp"

namespace unitedone {

namespace {

constexpr size_t kMaxConnections = 4096;

uint64_t fieldOr(const Game& game, std::string_view path, uint64_t fallback) {
  return game.field(path).value_or(fallback);
}

}  // namespace

std::vector<ConnectionInfo> SignalInspector::connections(const Game& game, uintptr_t signal) {
  std::vector<ConnectionInfo> result;
  if (signal == 0) return result;
  const Process& process = game.process();
  if (!process.isReadable(signal, 1)) return result;

  const auto slotOffset = game.field("Signal.slot");
  if (!slotOffset) return result;
  auto head = process.readPointer(signal + static_cast<uintptr_t>(*slotOffset));
  if (!head || *head == 0) return result;

  const uintptr_t nextOffset = fieldOr(game, "Connection.next", 0x10);
  const uintptr_t enabledOffset = fieldOr(game, "Connection.enabled", 0x20);
  const uintptr_t slotWrapperOffset = fieldOr(game, "Connection.slot_wrapper", 0x30);
  const uintptr_t refsOffset = fieldOr(game, "Signal.Slot.refs", 0x28);
  const uintptr_t isOnceOffset = fieldOr(game, "Signal.Slot.isOnce", 0xb5);
  const uintptr_t luaThreadOffset = fieldOr(game, "Signal.Slot.Refs.luaThread", 0x28);
  const uintptr_t luaThreadRefIdOffset = fieldOr(game, "Signal.Slot.Refs.luaThreadRefId", 0x30);
  const uintptr_t funcRefIdOffset = fieldOr(game, "Signal.Slot.Refs.funcRefId", 0x34);
  const uintptr_t disconnectedOffset = fieldOr(game, "Signals.SignalSlot.disconnected", 0x20);

  uintptr_t current = *head;
  for (size_t i = 0; i < kMaxConnections && current != 0; ++i) {
    if (!process.isReadable(current, 1)) break;

    ConnectionInfo info;
    info.connection = current;
    if (auto enabled = process.read<uint8_t>(current + enabledOffset)) {
      info.enabled = (*enabled & 0xFF) != 0;
    }
    if (auto wrapper = process.readPointer(current + slotWrapperOffset)) {
      if (*wrapper != 0 && process.isReadable(*wrapper, 1)) {
        info.slot = *wrapper;
        if (auto isOnce = process.read<uint8_t>(*wrapper + isOnceOffset)) {
          info.isOnce = (*isOnce & 0xFF) != 0;
        }
        if (auto disconnected = process.read<uint8_t>(*wrapper + disconnectedOffset)) {
          info.disconnected = (*disconnected & 0xFF) != 0;
        }
        if (auto refs = process.readPointer(*wrapper + refsOffset)) {
          if (*refs != 0 && process.isReadable(*refs, 1)) {
            if (auto thread = process.readPointer(*refs + luaThreadOffset)) {
              info.luaThread = *thread;
            }
            if (auto refId = process.read<uint32_t>(*refs + luaThreadRefIdOffset)) {
              info.luaThreadRefId = *refId;
            }
            if (auto funcId = process.read<uint32_t>(*refs + funcRefIdOffset)) {
              info.functionRefId = *funcId;
            }
          }
        }
      }
    }
    result.push_back(info);

    auto next = process.readPointer(current + nextOffset);
    if (!next || *next == 0 || *next == current) break;
    current = *next;
  }
  return result;
}

size_t SignalInspector::connectionCount(const Game& game, uintptr_t signal) {
  return connections(game, signal).size();
}

}  // namespace unitedone
