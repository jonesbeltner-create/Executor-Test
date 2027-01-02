#include "unitedone/executor/vm_dispatch.hpp"

#include <chrono>

namespace unitedone::executor {

namespace {

std::atomic<VmThreadDispatcher*> g_active{nullptr};

thread_local bool t_onVmThread = false;

void postResumeThunk(void* thread) {
  VmThreadDispatcher* dispatcher = g_active.load(std::memory_order_acquire);
  if (dispatcher) dispatcher->onPostResume(thread);
}

}  // namespace

VmThreadDispatcher::VmThreadDispatcher(DispatchExecutor executor) : executor_(std::move(executor)) {}

VmThreadDispatcher::~VmThreadDispatcher() {
  uninstall();
}

VmThreadDispatcher* VmThreadDispatcher::active() {
  return g_active.load(std::memory_order_acquire);
}

void VmThreadDispatcher::setActive(VmThreadDispatcher* dispatcher) {
  g_active.store(dispatcher, std::memory_order_release);
}

bool VmThreadDispatcher::install(uintptr_t slot, std::string* reason) {
  if (slot == 0) {
    if (reason) *reason = "no VM callback slot";
    return false;
  }
  void* thunk = reinterpret_cast<void*>(&postResumeThunk);
  void* current = *reinterpret_cast<void* volatile*>(slot);
  if (current != thunk) {
    originalCallback_ = reinterpret_cast<uintptr_t>(current);
    *reinterpret_cast<void* volatile*>(slot) = thunk;
  }
  slot_ = slot;
  installed_ = true;
  setActive(this);
  return true;
}

void VmThreadDispatcher::uninstall() {
  if (installed_ && slot_ != 0) {
    void* thunk = reinterpret_cast<void*>(&postResumeThunk);
    if (*reinterpret_cast<void* volatile*>(slot_) == thunk) {
      *reinterpret_cast<void* volatile*>(slot_) = reinterpret_cast<void*>(originalCallback_);
    }
  }
  if (active() == this) setActive(nullptr);
  installed_ = false;
  slot_ = 0;
}

void VmThreadDispatcher::onPostResume(void* thread) {
  const bool wasOnVmThread = t_onVmThread;
  t_onVmThread = true;
  if (originalCallback_ != 0) {
    reinterpret_cast<void (*)(void*)>(originalCallback_)(thread);
  }
  if (tick_) tick_();
  if (pending_.load(std::memory_order_acquire) != 0) {
    bool expected = false;
    if (draining_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
      drain(thread);
      draining_.store(false, std::memory_order_release);
    }
  }
  t_onVmThread = wasOnVmThread;
}

void VmThreadDispatcher::drain(void* thread) {
  for (;;) {
    std::shared_ptr<Pending> task;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      while (!queue_.empty()) {
        std::shared_ptr<Pending> candidate = queue_.front();
        queue_.pop_front();
        if (!candidate->cancelled) {
          task = std::move(candidate);
          break;
        }
      }
      pending_.store(queue_.size(), std::memory_order_release);
    }
    if (!task) return;
    ExecutionResult result = executor_(task->request, thread);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      task->result = std::move(result);
      task->done = true;
      pending_.store(queue_.size(), std::memory_order_release);
    }
    cv_.notify_all();
  }
}

bool VmThreadDispatcher::submit(DispatchRequest request, ExecutionResult& out, int timeoutMs) {
  if (t_onVmThread) {
    out = executor_(request, nullptr);
    return true;
  }
  auto task = std::make_shared<Pending>();
  task->request = std::move(request);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.push_back(task);
    pending_.store(queue_.size(), std::memory_order_release);
  }
  std::unique_lock<std::mutex> lock(mutex_);
  const auto timeout = std::chrono::milliseconds(timeoutMs < 0 ? 0 : timeoutMs);
  if (!cv_.wait_for(lock, timeout, [&] { return task->done; })) {
    task->cancelled = true;
    for (auto it = queue_.begin(); it != queue_.end(); ++it) {
      if (*it == task) {
        queue_.erase(it);
        break;
      }
    }
    pending_.store(queue_.size(), std::memory_order_release);
    return false;
  }
  out = task->result;
  return true;
}

}  // namespace unitedone::executor
