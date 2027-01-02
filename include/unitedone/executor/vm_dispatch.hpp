#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "unitedone/export.hpp"
#include "unitedone/executor/script_engine.hpp"

namespace unitedone::executor {

struct DispatchRequest {
  std::string chunkName;
  std::string payload;
};

// Runs one request on the game's Luau VM thread. `fromThread` is the
// lua_State whose resume triggered the hook (passed as lua_resume's `from`).
using DispatchExecutor = std::function<ExecutionResult(const DispatchRequest&, void* fromThread)>;

// Routes script executions onto the game's Luau VM thread.
//
// The dispatcher chains the global state's lua_Callbacks::postresume hook,
// which lua_resume invokes on the calling (VM) thread every time a script
// thread finishes or yields. Requests submitted from other threads are queued
// and executed there with a nested lua_resume, so the console thread never
// touches the game's Lua state while scripts are running.
class VmThreadDispatcher {
 public:
  explicit VmThreadDispatcher(DispatchExecutor executor);
  ~VmThreadDispatcher();

  VmThreadDispatcher(const VmThreadDispatcher&) = delete;
  VmThreadDispatcher& operator=(const VmThreadDispatcher&) = delete;

  // Installs the hook thunk into `slot`, the address of
  // lua_Callbacks::postresume inside the game's global_State. The previous
  // callback, if any, is chained and invoked first.
  bool install(uintptr_t slot, std::string* reason = nullptr);
  bool installed() const { return installed_; }
  uintptr_t originalCallback() const { return originalCallback_; }
  void uninstall();

  // Hook body; must run on the VM thread. `thread` is the lua_State that just
  // finished resuming.
  void onPostResume(void* thread);

  // Called on the VM thread after every script resumption (used to finish
  // work that was queued for the end of a resumption cycle).
  void setTick(std::function<void()> tick) { tick_ = std::move(tick); }

  // Enqueues a request and blocks until the VM thread ran it or `timeoutMs`
  // elapsed. A timed-out request is cancelled and will not run later.
  bool submit(DispatchRequest request, ExecutionResult& out, int timeoutMs);

  static VmThreadDispatcher* active();
  static void setActive(VmThreadDispatcher* dispatcher);

 private:
  struct Pending {
    DispatchRequest request;
    ExecutionResult result;
    bool done = false;
    bool cancelled = false;
  };

  void drain(void* thread);

  DispatchExecutor executor_;
  std::function<void()> tick_;
  std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<std::shared_ptr<Pending>> queue_;
  std::atomic<size_t> pending_{0};
  std::atomic<bool> draining_{false};
  uintptr_t slot_ = 0;
  uintptr_t originalCallback_ = 0;
  bool installed_ = false;
};

}  // namespace unitedone::executor
