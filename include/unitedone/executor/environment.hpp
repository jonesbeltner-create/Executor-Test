#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "unitedone/executor/filesystem.hpp"
#include "unitedone/export.hpp"
#include "unitedone/status.hpp"

namespace unitedone::executor {

// Bookkeeping for hookfunction / hookmetamethod / restorefunction.
struct HookRecord {
  std::string id;
  uintptr_t target = 0;
  uintptr_t replacement = 0;
  uintptr_t original = 0;
  bool active = false;
};

class HookRegistry {
 public:
  void record(HookRecord hook);
  std::optional<HookRecord> find(std::string_view id) const;
  std::optional<HookRecord> findByTarget(uintptr_t target) const;
  bool restore(std::string_view id);
  std::vector<HookRecord> all() const;
  size_t size() const { return hooks_.size(); }

 private:
  std::vector<HookRecord> hooks_;
};

struct HttpRequest {
  std::string method = "GET";
  std::string url;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
  int timeoutMs = 15000;
};

struct HttpResponse {
  int status = 0;
  std::string body;
  std::vector<std::pair<std::string, std::string>> headers;
};

using HttpHandler = std::function<Result<HttpResponse>(const HttpRequest&)>;
using ClipboardHandler = std::function<Result<void>(std::string_view)>;

// Process-wide executor state backing the UNC environment:
// sandboxed filesystem, hook registry, clipboard, HTTP bridge, per-VM global
// environment registry (getgenv) and thread identity (getthreadidentity).
class Environment {
 public:
  Environment();

  SandboxFilesystem& filesystem() { return filesystem_; }
  const SandboxFilesystem& filesystem() const { return filesystem_; }
  HookRegistry& hooks() { return hooks_; }
  const HookRegistry& hooks() const { return hooks_; }

  void setClipboardHandler(ClipboardHandler handler);
  Result<void> setClipboard(std::string_view text);
  const std::string& clipboard() const { return clipboard_; }

  void setHttpHandler(HttpHandler handler);
  bool hasHttpHandler() const { return static_cast<bool>(httpHandler_); }
  Result<HttpResponse> http(const HttpRequest& request) const;

  // getgenv / getrenv foundation: maps a Luau state to its executor table.
  void* globalEnvironment(void* luaState) const;
  void bindGlobalEnvironment(void* luaState, void* environment);
  std::vector<void*> knownStates() const;

  int identity() const { return identity_; }
  void setIdentity(int identity) { identity_ = identity; }

 private:
  SandboxFilesystem filesystem_;
  HookRegistry hooks_;
  ClipboardHandler clipboardHandler_;
  std::string clipboard_;
  HttpHandler httpHandler_;
  std::unordered_map<void*, void*> globalEnvironments_;
  int identity_ = 2;
};

}  // namespace unitedone::executor
