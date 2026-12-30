#include "unitedone/executor/environment.hpp"

namespace unitedone::executor {

void HookRegistry::record(HookRecord hook) {
  for (HookRecord& existing : hooks_) {
    if (existing.id == hook.id) {
      existing = std::move(hook);
      return;
    }
  }
  hooks_.push_back(std::move(hook));
}

std::optional<HookRecord> HookRegistry::find(std::string_view id) const {
  for (const HookRecord& hook : hooks_) {
    if (hook.id == id) return hook;
  }
  return std::nullopt;
}

std::optional<HookRecord> HookRegistry::findByTarget(uintptr_t target) const {
  for (const HookRecord& hook : hooks_) {
    if (hook.target == target) return hook;
  }
  return std::nullopt;
}

bool HookRegistry::restore(std::string_view id) {
  for (HookRecord& hook : hooks_) {
    if (hook.id == id) {
      if (!hook.active) return false;
      hook.active = false;
      return true;
    }
  }
  return false;
}

std::vector<HookRecord> HookRegistry::all() const {
  return hooks_;
}

Environment::Environment() = default;

void Environment::setClipboardHandler(ClipboardHandler handler) {
  clipboardHandler_ = std::move(handler);
}

Result<void> Environment::setClipboard(std::string_view text) {
  if (clipboardHandler_) {
    auto status = clipboardHandler_(text);
    if (!status) return status;
  }
  clipboard_ = std::string(text);
  return Result<void>();
}

void Environment::setHttpHandler(HttpHandler handler) {
  httpHandler_ = std::move(handler);
}

Result<HttpResponse> Environment::http(const HttpRequest& request) const {
  if (!httpHandler_) {
    return Result<HttpResponse>::failure(
        kUnsupported, "no HTTP handler registered (the mobile app must install one)");
  }
  if (request.url.empty()) {
    return Result<HttpResponse>::failure(kInvalidArgument, "HTTP request URL is empty");
  }
  return httpHandler_(request);
}

void* Environment::globalEnvironment(void* luaState) const {
  auto it = globalEnvironments_.find(luaState);
  return it == globalEnvironments_.end() ? nullptr : it->second;
}

void Environment::bindGlobalEnvironment(void* luaState, void* environment) {
  if (luaState) globalEnvironments_[luaState] = environment;
}

std::vector<void*> Environment::knownStates() const {
  std::vector<void*> states;
  states.reserve(globalEnvironments_.size());
  for (const auto& entry : globalEnvironments_) states.push_back(entry.first);
  return states;
}

}  // namespace unitedone::executor
