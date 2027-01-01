#include "unitedone/taskscheduler.hpp"

#include "unitedone/game.hpp"
#include "unitedone/platform.hpp"

namespace unitedone {

namespace {

std::string readJobString(const Process& process, uintptr_t address) {
  if (address == 0 || !process.isReadable(address, 1)) return {};
  if (auto text = readRobloxString(process, address, 8)) return *text;
  if (auto pointer = process.readPointer(address)) {
    if (*pointer != 0) {
      if (auto text = process.readCString(*pointer)) return *text;
    }
  }
  if (auto text = process.readCString(address)) return *text;
  return {};
}

}  // namespace

TaskScheduler::TaskScheduler(const Game* game, uintptr_t address)
    : game_(game), address_(address) {}

std::optional<TaskScheduler> TaskScheduler::fromGame(const Game& game) {
  auto address = game.taskSchedulerAddress();
  if (!address) return std::nullopt;
  return TaskScheduler(&game, *address);
}

std::vector<TaskScheduler::Job> TaskScheduler::jobs() const {
  std::vector<Job> result;
  if (!valid()) return result;

  auto startOffset = game_->field("TaskScheduler.JobStart");
  auto endOffset = game_->field("TaskScheduler.JobEnd");
  auto nameOffset = game_->field("TaskScheduler.JobName");
  auto typeNameOffset = game_->field("TaskScheduler.JobTypeName");
  if (!startOffset || !endOffset) return result;

  const Process& process = game_->process();
  auto begin = process.readPointer(address_ + static_cast<uintptr_t>(*startOffset));
  auto end = process.readPointer(address_ + static_cast<uintptr_t>(*endOffset));
  if (!begin || !end || *begin == 0 || *end <= *begin) return result;

  const uintptr_t span = *end - *begin;
  size_t stride = game_->options().jobStride;
  if (stride == 0 || span % stride != 0) {
    if (span % sizeof(uintptr_t) == 0) {
      stride = sizeof(uintptr_t);
    } else {
      return result;
    }
  }
  const uintptr_t count = span / stride;
  if (count == 0 || count > 100000) return result;

  result.reserve(static_cast<size_t>(count));
  for (uintptr_t i = 0; i < count; ++i) {
    auto jobPointer = process.readPointer(*begin + i * stride);
    if (!jobPointer || *jobPointer == 0) continue;
    if (!process.isReadable(*jobPointer, 1)) continue;
    Job job;
    job.address = *jobPointer;
    if (nameOffset) {
      job.name = readJobString(process, job.address + static_cast<uintptr_t>(*nameOffset));
    }
    if (typeNameOffset) {
      job.typeName = readJobString(process, job.address + static_cast<uintptr_t>(*typeNameOffset));
    }
    result.push_back(std::move(job));
  }
  return result;
}

std::optional<TaskScheduler::Job> TaskScheduler::findJob(std::string_view name) const {
  for (const Job& job : jobs()) {
    if (job.name == name || job.typeName == name) return job;
  }
  return std::nullopt;
}

std::optional<double> TaskScheduler::targetFps() const {
  if (!valid()) return std::nullopt;
  auto slot = game_->resolve("TaskScheduler.TargetFps");
  if (!slot) return std::nullopt;
  auto value = game_->process().read<float>(*slot);
  if (!value) return std::nullopt;
  return static_cast<double>(*value);
}

bool TaskScheduler::setTargetFps(float fps) {
  if (!valid() || !game_->process().isSelf()) return false;
  if (fps <= 0.0f || fps > 10000.0f) return false;
  auto slot = game_->resolve("TaskScheduler.TargetFps");
  if (!slot || !game_->process().isWritable(*slot, sizeof(float))) return false;
  return game_->process().write<float>(*slot, fps);
}

std::optional<double> TaskScheduler::frameDelay() const {
  if (!valid()) return std::nullopt;
  auto offset = game_->field("TaskScheduler.FrameDelay");
  if (!offset) return std::nullopt;
  const uintptr_t address = address_ + static_cast<uintptr_t>(*offset);
  if (auto asFloat = game_->process().read<float>(address)) {
    if (*asFloat > 0.0f && *asFloat < 1000.0f) return static_cast<double>(*asFloat);
  }
  if (auto asDouble = game_->process().read<double>(address)) {
    if (*asDouble > 0.0 && *asDouble < 1000.0) return *asDouble;
  }
  return std::nullopt;
}

std::optional<double> TaskScheduler::frameDelaySeconds() const {
  if (!valid()) return std::nullopt;
  if (game_->process().isSelf()) {
    if (auto address = game_->resolve("TaskScheduler.GetFrameDelay")) {
      if (game_->isExecutableAddress(*address)) {
        using GetFn = double (*)();
        const double delay = reinterpret_cast<GetFn>(makeFunctionPointer(*address))();
        if (delay >= 0.0 && delay < 3600.0) return delay;
      }
    }
  }
  auto delayOffset = game_->field("TaskScheduler.FrameDelay");
  if (!delayOffset) return std::nullopt;
  uintptr_t slot = address_ + static_cast<uintptr_t>(*delayOffset);
  auto overrideOffset = game_->field("TaskScheduler.FrameDelayOverride");
  auto savedOffset = game_->field("TaskScheduler.FrameDelaySaved");
  if (overrideOffset && savedOffset) {
    const auto overridden =
        game_->process().read<uint8_t>(address_ + static_cast<uintptr_t>(*overrideOffset));
    if (overridden && *overridden != 0) {
      slot = address_ + static_cast<uintptr_t>(*savedOffset);
    }
  }
  return game_->process().read<double>(slot);
}

bool TaskScheduler::setFrameDelaySeconds(double seconds) const {
  if (!valid() || !game_->process().isSelf()) return false;
  if (!(seconds >= 0.0) || seconds > 3600.0) return false;
  if (auto address = game_->resolve("TaskScheduler.SetFrameDelay")) {
    if (game_->isExecutableAddress(*address)) {
      using SetFn = void (*)(double);
      reinterpret_cast<SetFn>(makeFunctionPointer(*address))(seconds);
      return true;
    }
  }
  auto delayOffset = game_->field("TaskScheduler.FrameDelay");
  if (!delayOffset) return false;
  uintptr_t slot = address_ + static_cast<uintptr_t>(*delayOffset);
  auto overrideOffset = game_->field("TaskScheduler.FrameDelayOverride");
  auto savedOffset = game_->field("TaskScheduler.FrameDelaySaved");
  if (overrideOffset && savedOffset) {
    const auto overridden =
        game_->process().read<uint8_t>(address_ + static_cast<uintptr_t>(*overrideOffset));
    if (overridden && *overridden != 0) {
      slot = address_ + static_cast<uintptr_t>(*savedOffset);
    }
  }
  return game_->process().write<double>(slot, seconds);
}

}  // namespace unitedone
