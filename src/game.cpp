#include "unitedone/game.hpp"

#include <algorithm>
#include <chrono>
#include <sstream>
#include <thread>

namespace unitedone {

namespace {

std::string hexString(uint64_t value) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "0x%llx", static_cast<unsigned long long>(value));
  return std::string(buffer);
}

std::string describeLoadedModules(const std::vector<ModuleInfo>& modules) {
  std::string out;
  const size_t limit = std::min<size_t>(modules.size(), 12);
  for (size_t i = 0; i < limit; ++i) {
    if (i != 0) out += ", ";
    out += modules[i].name;
  }
  if (modules.size() > limit) out += ", ...";
  return out;
}

std::string joinIssues(const std::vector<std::string>& issues, size_t limit = 3) {
  std::string out;
  const size_t count = std::min(issues.size(), limit);
  for (size_t i = 0; i < count; ++i) {
    if (i != 0) out += "; ";
    out += issues[i];
  }
  if (issues.size() > count) {
    out += "; ... (" + std::to_string(issues.size() - count) + " more)";
  }
  return out;
}

constexpr std::string_view kRequiredOffsets[] = {
    "FakeDataModel.Pointer", "FakeDataModel.RealDataModel", "DataModel.Children",
    "DataModel.PlaceId",     "DataModel.GameLoaded",        "DataModel.ScriptContext",
    "Instance.Name",         "Instance.NameString",        "Instance.Parent",
    "TaskScheduler.Pointer", "TaskScheduler.JobStart",      "TaskScheduler.JobEnd",
    "TaskScheduler.JobName",
};

}  // namespace

Json SelfTestReport::toJson() const {
  Json document = Json::object();
  document.set("ok", Json(ok));
  Json list = Json::array();
  for (const SelfTestCheck& check : checks) {
    Json item = Json::object();
    item.set("name", Json(check.name));
    item.set("ok", Json(check.ok));
    item.set("detail", Json(check.detail));
    list.push(std::move(item));
  }
  document.set("checks", std::move(list));
  return document;
}

std::string SelfTestReport::summary() const {
  size_t passed = 0;
  std::string out;
  for (const SelfTestCheck& check : checks) {
    if (check.ok) ++passed;
    out += (check.ok ? "[ ok ] " : "[FAIL] ");
    out += check.name;
    if (!check.detail.empty()) out += " - " + check.detail;
    out += '\n';
  }
  out += std::to_string(passed) + "/" + std::to_string(checks.size()) + " checks passed";
  return out;
}

Game::Game(Process* process, OffsetTable offsets, GameOptions options, uintptr_t mainBase,
           uintptr_t hyperionBase, size_t mainModuleSize, size_t hyperionModuleSize)
    : process_(process),
      offsets_(std::move(offsets)),
      options_(options),
      mainBase_(mainBase),
      hyperionBase_(hyperionBase),
      mainModuleSize_(mainModuleSize),
      hyperionModuleSize_(hyperionModuleSize) {}

Result<Game> Game::attach(Process& process, OffsetTable offsets, GameOptions options) {
  if (!process.isAlive()) {
    return Result<Game>::failure(kNotAttached, "target process is not alive");
  }

  const std::string targetPlatform(platformName(process.platform()));
  const Platform offsetPlatform = parsePlatform(offsets.platform()).value_or(Platform::Unknown);
  if (offsetPlatform != process.platform() && !options.allowPlatformMismatch) {
    return Result<Game>::failure(
        kInvalidOffsets,
        "offset set targets platform '" + offsets.platform() + "' but the target process is '" +
            targetPlatform +
            "'; load the matching offset set before attaching (calling or writing with another "
            "platform's offsets crashes the game)");
  }

  const std::string& moduleName = offsets.moduleName();
  if (moduleName.empty()) {
    return Result<Game>::failure(
        kInvalidOffsets,
        "offset set has no module name; set 'module' to the game binary "
        "(iOS: RobloxPlayer, Android: libroblox.so, Windows: RobloxPlayerBeta.dll)");
  }
  auto mainModule = process.module(moduleName);
  if (!mainModule) {
    std::ostringstream message;
    message << "module '" << moduleName << "' not found in " << targetPlatform << " process";
    const auto loaded = process.modules();
    if (!loaded.empty()) message << " (loaded: " << describeLoadedModules(loaded) << ")";
    const bool mobilePlatform =
        process.platform() == Platform::Ios || process.platform() == Platform::Android;
    const bool mobileModule = !moduleNameEquals(moduleName, "RobloxPlayerBeta.dll");
    if (mobilePlatform || mobileModule) {
      message << "; load the matching mobile offset set before attaching";
    }
    return Result<Game>::failure(kModuleNotFound, message.str());
  }

  uintptr_t hyperionBase = mainModule->base;
  size_t hyperionSize = mainModule->size;
  if (!offsets.hyperionModuleName().empty() &&
      !moduleNameEquals(offsets.hyperionModuleName(), moduleName)) {
    if (auto hyperionModule = process.module(offsets.hyperionModuleName())) {
      hyperionBase = hyperionModule->base;
      hyperionSize = hyperionModule->size;
    }
  }

  const auto rangeIssues = offsets.validateRanges(mainModule->size, hyperionSize);
  if (!rangeIssues.empty()) {
    return Result<Game>::failure(
        kInvalidOffsets,
        "offset set does not match module '" + moduleName + "' (" + hexString(mainModule->size) +
            "): " + joinIssues(rangeIssues) +
            "; capture offsets for this exact build before attaching");
  }

  return Game(&process, std::move(offsets), options, mainModule->base, hyperionBase,
              mainModule->size, hyperionSize);
}

bool Game::containsMainAddress(uintptr_t address) const {
  return mainBase_ != 0 && address >= mainBase_ &&
         address - mainBase_ < static_cast<uintptr_t>(mainModuleSize_);
}

bool Game::containsHyperionAddress(uintptr_t address) const {
  return hyperionBase_ != 0 && address >= hyperionBase_ &&
         address - hyperionBase_ < static_cast<uintptr_t>(hyperionModuleSize_);
}

bool Game::isExecutableAddress(uintptr_t address) const {
  if (address == 0) return false;
  auto region = process_->regionAt(address);
  return region && region->executable();
}

std::optional<uintptr_t> Game::resolve(std::string_view path) const {
  return offsets_.resolve(path, mainBase_, hyperionBase_);
}

std::optional<uintptr_t> Game::resolveMainRva(std::string_view path) const {
  const OffsetEntry* entry = offsets_.entry(path);
  if (!entry || entry->kind != OffsetKind::Rva) return std::nullopt;
  return mainBase_ + static_cast<uintptr_t>(entry->value);
}

std::optional<uintptr_t> Game::resolveHyperionRva(std::string_view path) const {
  const OffsetEntry* entry = offsets_.entry(path);
  if (!entry || entry->kind != OffsetKind::HyperionRva) return std::nullopt;
  return hyperionBase_ + static_cast<uintptr_t>(entry->value);
}

std::optional<uint64_t> Game::field(std::string_view path) const {
  const OffsetEntry* entry = offsets_.entry(path);
  if (!entry || entry->kind == OffsetKind::String) return std::nullopt;
  return entry->value;
}

std::optional<uintptr_t> Game::fakeDataModel() const {
  auto pointerSlot = resolve("FakeDataModel.Pointer");
  if (!pointerSlot) return std::nullopt;
  auto fake = process_->readPointer(*pointerSlot);
  if (!fake || *fake == 0) return std::nullopt;
  const uintptr_t pointer = stripPointer(*fake);
  if (!process_->isReadable(pointer, 1)) return std::nullopt;
  return pointer;
}

std::optional<uintptr_t> Game::visualEngine() const {
  auto pointerSlot = resolve("VisualEngine.Pointer");
  if (!pointerSlot) return std::nullopt;
  auto engine = process_->readPointer(*pointerSlot);
  if (!engine || *engine == 0) return std::nullopt;
  const uintptr_t pointer = stripPointer(*engine);
  if (!process_->isReadable(pointer, 1)) return std::nullopt;
  return pointer;
}

std::optional<uintptr_t> Game::dataModel() const {
  // RealDataModel == 0 means the FakeDataModel.Pointer slot already holds the
  // DataModel itself (iOS keeps it in DataModelServices::currentDataModel as a
  // shared_ptr<DataModel>, there is no FakeDataModel object to walk through).
  const auto realOffset = field("FakeDataModel.RealDataModel")
                              .value_or(field("DataModel.FakeDataModelToDataModel").value_or(0x1f8));
  if (auto fake = fakeDataModel()) {
    if (realOffset == 0) return *fake;
    auto real = process_->readPointer(*fake + static_cast<uintptr_t>(realOffset));
    if (real && *real != 0) {
      const uintptr_t pointer = stripPointer(*real);
      if (process_->isReadable(pointer, 1)) return pointer;
    }
  }
  if (realOffset == 0) return std::nullopt;
  // Fallback: VisualEngine -> FakeDataModel -> RealDataModel.
  if (auto engine = visualEngine()) {
    if (auto fakeOffset = field("VisualEngine.FakeDataModel")) {
      auto fake = process_->readPointer(*engine + static_cast<uintptr_t>(*fakeOffset));
      if (fake && *fake != 0) {
        const uintptr_t fakePointer = stripPointer(*fake);
        if (process_->isReadable(fakePointer, 1)) {
          auto real = process_->readPointer(fakePointer + static_cast<uintptr_t>(realOffset));
          if (real && *real != 0) {
            const uintptr_t pointer = stripPointer(*real);
            if (process_->isReadable(pointer, 1)) return pointer;
          }
        }
      }
    }
  }
  return std::nullopt;
}

std::optional<uintptr_t> Game::scriptContext() const {
  auto dm = dataModel();
  if (!dm) return std::nullopt;
  // DataModel.ScriptContext == 0 means the build keeps no direct field for the
  // service; locate it through the DataModel children by instance name.
  if (auto offset = field("DataModel.ScriptContext"); offset && *offset != 0) {
    if (auto context = process_->readPointer(*dm + static_cast<uintptr_t>(*offset))) {
      if (*context != 0) {
        const uintptr_t pointer = stripPointer(*context);
        if (process_->isReadable(pointer, 1)) return pointer;
      }
    }
  }
  for (const char* name : {"Script Context", "ScriptContext"}) {
    if (auto service = this->service(name)) return service->address();
  }
  return std::nullopt;
}

std::optional<uintptr_t> Game::taskSchedulerAddress() const {
  auto pointerSlot = resolve("TaskScheduler.Pointer");
  if (!pointerSlot) return std::nullopt;
  auto scheduler = process_->readPointer(*pointerSlot);
  if (!scheduler || *scheduler == 0) return std::nullopt;
  const uintptr_t pointer = stripPointer(*scheduler);
  if (!process_->isReadable(pointer, 1)) return std::nullopt;
  return pointer;
}

std::optional<uintptr_t> Game::flowEventsManager() const {
  auto pointerSlot = resolve("FlowEvents.ManagerPtr");
  if (!pointerSlot) return std::nullopt;
  auto manager = process_->readPointer(*pointerSlot);
  if (!manager || *manager == 0) return std::nullopt;
  const uintptr_t pointer = stripPointer(*manager);
  if (!process_->isReadable(pointer, 1)) return std::nullopt;
  return pointer;
}

std::optional<uint64_t> Game::placeId() const {
  auto dm = dataModel();
  auto offset = field("DataModel.PlaceId");
  if (!dm || !offset) return std::nullopt;
  auto value = process_->read<int64_t>(*dm + static_cast<uintptr_t>(*offset));
  if (!value) return std::nullopt;
  return static_cast<uint64_t>(*value);
}

std::optional<bool> Game::gameLoaded() const {
  auto dm = dataModel();
  auto offset = field("DataModel.GameLoaded");
  if (!dm || !offset) return std::nullopt;
  auto value = process_->read<uint8_t>(*dm + static_cast<uintptr_t>(*offset));
  if (!value) return std::nullopt;
  return *value != 0;
}

std::optional<Instance> Game::gameInstance() const {
  auto dm = dataModel();
  if (!dm) return std::nullopt;
  return Instance(this, *dm);
}

std::optional<Instance> Game::service(std::string_view name) const {
  auto dm = dataModel();
  if (!dm) return std::nullopt;
  const Instance root(this, *dm);
  for (const Instance& child : root.children()) {
    if (auto className = child.className()) {
      if (*className == name) return child;
    }
    if (auto childName = child.name()) {
      if (*childName == name) return child;
    }
  }
  return std::nullopt;
}

std::optional<TaskScheduler> Game::scheduler() const {
  return TaskScheduler::fromGame(*this);
}

FFlags Game::fflags() const {
  return FFlags(this);
}

LuauVm Game::luau() const {
  return LuauVm::fromGame(*this);
}

bool Game::waitForDataModel(int timeoutMs) const {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  while (true) {
    if (dataModel().has_value()) return true;
    if (std::chrono::steady_clock::now() >= deadline) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
  }
}

bool Game::waitForGameLoaded(int timeoutMs) const {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  while (true) {
    auto loaded = gameLoaded();
    if (loaded && *loaded) return true;
    if (std::chrono::steady_clock::now() >= deadline) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
  }
}

SelfTestReport Game::runSelfTest() const {
  SelfTestReport report;
  const auto add = [&](std::string name, bool ok, std::string detail) {
    report.checks.push_back(SelfTestCheck{std::move(name), ok, std::move(detail)});
  };

  const std::string targetPlatform(platformName(process_->platform()));
  add("platform.offset_set",
      parsePlatform(offsets_.platform()).value_or(Platform::Unknown) == process_->platform(),
      "offset set '" + offsets_.platform() + "', target '" + targetPlatform + "'");
  add("process.in_process", process_->isSelf(),
      process_->isSelf() ? "in-process (injected) backend"
                         : "external process backend: function calls and execution unavailable");
  add("module.main", mainBase_ != 0 && mainModuleSize_ > 0,
      "base " + hexString(mainBase_) + " size " + hexString(mainModuleSize_));
  add("module.hyperion", hyperionBase_ != 0 && hyperionModuleSize_ > 0,
      "base " + hexString(hyperionBase_) + " size " + hexString(hyperionModuleSize_));
  add("module.readable", process_->isReadable(mainBase_, 4),
      "module header at " + hexString(mainBase_));

  std::vector<std::string> missing;
  for (const std::string_view path : kRequiredOffsets) {
    if (!offsets_.contains(path)) missing.emplace_back(path);
  }
  add("offsets.required", missing.empty(),
      missing.empty() ? "all required paths present" : "missing: " + joinIssues(missing, 6));

  const auto rangeIssues = offsets_.validateRanges(mainModuleSize_, hyperionModuleSize_);
  add("offsets.ranges", rangeIssues.empty(),
      rangeIssues.empty() ? "all RVAs inside module bounds" : joinIssues(rangeIssues));

  auto fake = fakeDataModel();
  add("fakedatamodel.pointer", fake.has_value(),
      fake ? "fake DataModel at " + hexString(*fake) : "FakeDataModel.Pointer not readable");

  auto dm = dataModel();
  add("datamodel.pointer", dm.has_value(),
      dm ? "DataModel at " + hexString(*dm) : "FakeDataModel -> RealDataModel chain not readable");
  if (dm) {
    const Instance root(this, *dm);
    auto name = root.name();
    // The DataModel name is "LuaApp" on the home screen and the experience
    // name ("Ugc", "Game", ...) in-game, so any readable non-empty name passes.
    add("datamodel.name", name.has_value() && !name->empty(),
        name ? "name '" + *name + "'" : "name not readable");
    auto place = placeId();
    add("datamodel.placeid", place.has_value(),
        place ? "PlaceId " + std::to_string(*place) : "PlaceId not readable");
    auto loaded = gameLoaded();
    add("datamodel.gameloaded", loaded.has_value(),
        loaded ? (*loaded ? "loaded" : "not loaded yet") : "GameLoaded not readable");
  } else {
    add("datamodel.name", false, "DataModel unavailable");
    add("datamodel.placeid", false, "DataModel unavailable");
    add("datamodel.gameloaded", false, "DataModel unavailable");
  }

  auto context = scriptContext();
  add("scriptcontext", context.has_value(),
      context ? "ScriptContext at " + hexString(*context) : "ScriptContext not readable");
  auto engine = visualEngine();
  add("visualengine", true,
      engine ? "VisualEngine at " + hexString(*engine) : "not present (optional)");

  auto sched = scheduler();
  if (sched) {
    const auto jobs = sched->jobs();
    add("taskscheduler", !jobs.empty(), std::to_string(jobs.size()) + " jobs");
    const bool hasHeartbeat = sched->findJob("Heartbeat").has_value();
    const bool hasScriptJob = sched->findJob("WaitingHybridScriptsJob").has_value();
    add("taskscheduler.jobs", hasHeartbeat || hasScriptJob,
        std::string("Heartbeat: ") + (hasHeartbeat ? "yes" : "no") +
            ", WaitingHybridScriptsJob: " + (hasScriptJob ? "yes" : "no"));
  } else {
    add("taskscheduler", false, "TaskScheduler.Pointer not readable");
    add("taskscheduler.jobs", false, "TaskScheduler unavailable");
  }

  auto registry = fflags().registryAddress();
  add("fflags.registry", registry && process_->isReadable(*registry, 1),
      registry ? "registry slot at " + hexString(*registry) : "FFlags.Registry not resolved");

  const LuauVm vm = luau();
  const auto invalidEntryPoints = vm.invalidEntryPoints();
  const bool callEntryPresent = vm.api().pcall || vm.api().resume;
  const bool entryPointsPresent = vm.api().load && callEntryPresent && vm.api().newthread &&
                                  vm.api().tolstring;
  std::string luauDetail;
  if (!entryPointsPresent) {
    luauDetail = "missing entry points:";
    if (!vm.api().newthread) luauDetail += " lua_newthread";
    if (!vm.api().load) luauDetail += " luau_load";
    if (!callEntryPresent) luauDetail += " lua_pcall (or lua_resume)";
    if (!vm.api().tolstring) luauDetail += " luaL_tolstring";
    luauDetail += " (add them to the runtime offset set)";
  } else if (!invalidEntryPoints.empty()) {
    luauDetail = "entry points outside executable memory: " + joinIssues(invalidEntryPoints, 6);
  } else {
    luauDetail =
        "luau_load / lua_pcall(or lua_resume) / lua_newthread / luaL_tolstring resolved in "
        "executable memory";
  }
  add("luau.entrypoints", entryPointsPresent && invalidEntryPoints.empty(), luauDetail);

  auto state = vm.globalState();
  add("luau.globalstate", state.has_value(),
      state ? "global lua_State at " + hexString(reinterpret_cast<uintptr_t>(*state))
            : "ScriptContext.GlobalState (or GlobalStateXor) / DataModel.GlobalState missing or "
              "unreadable");

  add("pointer.auth", true,
      pointerAuthenticationActive() ? "arm64e pointer authentication active (pointers stripped/signed)"
                                    : "pointer authentication not active");

  report.ok = true;
  for (const SelfTestCheck& check : report.checks) {
    if (!check.ok) {
      report.ok = false;
      break;
    }
  }
  return report;
}

bool Game::executionReady(std::string* reason) const {
  if (!process_->isSelf()) {
    if (reason) *reason = "UnitedOne is not running inside the Roblox process";
    return false;
  }
  const LuauVm vm = luau();
  if (!vm.api().newthread || !vm.api().load || !(vm.api().pcall || vm.api().resume) ||
      !vm.api().tolstring) {
    if (reason) {
      *reason =
          "missing Luau entry points (lua_newthread / luau_load / lua_pcall or lua_resume / "
          "luaL_tolstring)";
    }
    return false;
  }
  const auto invalid = vm.invalidEntryPoints();
  if (!invalid.empty()) {
    if (reason) *reason = "Luau entry points outside executable memory: " + joinIssues(invalid);
    return false;
  }
  if (!vm.globalState().has_value()) {
    if (reason) {
      *reason =
          "global Lua state not available (add ScriptContext.GlobalState or "
          "ScriptContext.GlobalStateXor to the offset set)";
    }
    return false;
  }
  return true;
}

}  // namespace unitedone
