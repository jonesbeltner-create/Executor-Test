#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "unitedone/export.hpp"

namespace unitedone {

class Game;

class TaskScheduler {
 public:
  TaskScheduler() = default;
  TaskScheduler(const Game* game, uintptr_t address);

  static std::optional<TaskScheduler> fromGame(const Game& game);

  bool valid() const { return game_ != nullptr && address_ != 0; }
  explicit operator bool() const { return valid(); }
  uintptr_t address() const { return address_; }

  struct Job {
    uintptr_t address = 0;
    std::string name;
    std::string typeName;
  };

  std::vector<Job> jobs() const;
  std::optional<Job> findJob(std::string_view name) const;
  std::optional<double> targetFps() const;
  std::optional<double> frameDelay() const;
  // In-process only: writes the TargetFps float (setfpscap foundation).
  bool setTargetFps(float fps);
  // Frame delay in seconds (the TaskScheduler field the engine paces frames
  // with; 1/60 at the default 60 FPS). The getter/setter call the engine
  // helpers when the offset set provides them and otherwise read/write the
  // active delay slot directly.
  std::optional<double> frameDelaySeconds() const;
  bool setFrameDelaySeconds(double seconds) const;

 private:
  const Game* game_ = nullptr;
  uintptr_t address_ = 0;
};

}  // namespace unitedone
